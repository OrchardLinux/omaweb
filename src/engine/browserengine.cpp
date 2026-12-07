#include "browserengine.h"

#include "webkitfilterstore.h"
#include "waylandsubsurface.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <libsoup/soup.h>
#include <limits>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <QStandardPaths>

#include <unistd.h>

namespace omaweb {

namespace {
BrowserEngine *s_instance = nullptr;
}

BrowserEngine *BrowserEngine::instance()
{
    return s_instance;
}

BrowserEngine::BrowserEngine(QObject *parent)
    : QObject(parent)
{
    Q_ASSERT(!s_instance);
    s_instance = this;
}

BrowserEngine::~BrowserEngine()
{
    m_filter.reset();
    m_filterStore.reset();
    if (m_context)
        g_object_unref(m_context);
    if (m_session)
        g_object_unref(m_session);
    if (m_display)
        g_object_unref(m_display);
    s_instance = nullptr;
}

static const char *mobileUserAgent()
{
    // Berkay Kösebay's choice (omarchy-a#193): sites send their light
    // mobile pages.
    return "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) "
           "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 "
           "Mobile/15E148 Safari/604.1";
}

static const char *desktopUserAgent()
{
    return "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) "
           "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Safari/605.1.15";
}

const char *BrowserEngine::userAgentForWindow(QQuickWindow *window)
{
    const QByteArray mode = qgetenv("OMAWEB_UA");
    if (mode == "desktop")
        return desktopUserAgent();
    if (mode == "auto" && window && window->screen()) {
        const QSize screen = window->screen()->size();
        if (qMin(screen.width(), screen.height()) >= 600)
            return desktopUserAgent();
    }
    return mobileUserAgent();
}

static qint64 physicalMemory()
{
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && pageSize > 0 ? qint64(pages) * pageSize : 0;
}

bool BrowserEngine::lowMemoryDevice()
{
    const qint64 bytes = physicalMemory();
    return bytes > 0 && bytes <= (qint64(2) << 30);
}

// Before Qt opens its own GL context and before a resident session can
// spawn a WebKit process. Explicit driver and WebKit settings win.
void BrowserEngine::configureGraphicsEnvironment(bool software)
{
    if (!qEnvironmentVariableIsSet("ZINK_IDLE_TRIM") && qgetenv("OMAWEB_ZINK_IDLE_TRIM") != "0")
        qputenv("ZINK_IDLE_TRIM", "1");
    if (!qEnvironmentVariableIsSet("WEBKIT_SKIA_MSAA_SAMPLE_COUNT")) {
        const auto samples = qgetenv("OMAWEB_SKIA_MSAA");
        if (samples == "4" || samples == "0")
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", samples);
        else if (samples.isEmpty() && lowMemoryDevice())
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", "0");
    }
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (cores > 0 && cores <= 2 && !qEnvironmentVariableIsSet("WEBKIT_SKIA_ENABLE_DDL")
        && qgetenv("OMAWEB_SKIA_DDL_AUTO") != "1")
        qputenv("WEBKIT_SKIA_ENABLE_DDL", "0");
    if (!software && cores > 0 && cores <= 2 && !qEnvironmentVariableIsSet("WEBKIT_SKIA_GPU_PAINTING_THREADS")
        && qgetenv("OMAWEB_SKIA_THREADS_AUTO") != "1")
        qputenv("WEBKIT_SKIA_GPU_PAINTING_THREADS", "1");
}

static WebKitMemoryPressureSettings *pressureSettings(unsigned limitMiB, double interval)
{
    auto *settings = webkit_memory_pressure_settings_new();
    webkit_memory_pressure_settings_set_memory_limit(settings, limitMiB);
    webkit_memory_pressure_settings_set_kill_threshold(settings, 0);
    webkit_memory_pressure_settings_set_strict_threshold(settings, 0.75);
    webkit_memory_pressure_settings_set_conservative_threshold(settings, 0.50);
    webkit_memory_pressure_settings_set_poll_interval(settings, interval);
    return settings;
}

QString BrowserEngine::dataDir()
{
    const QByteArray override = qgetenv("OMAWEB_DATA_DIR");
    if (!override.isEmpty())
        return QString::fromLocal8Bit(override);
    return QStringLiteral(OMAWEB_DATADIR);
}

WebKitUserContentFilter *BrowserEngine::compiledFilter() const
{
    return m_filterStore ? m_filterStore->filter() : nullptr;
}

bool BrowserEngine::enableWaylandSubsurfaces()
{
    m_wayland = WaylandDisplay::probe();
    return bool(m_wayland);
}

bool BrowserEngine::ensureDisplay(QQuickWindow *window, QString *error)
{
    QSGRendererInterface *renderer = window ? window->rendererInterface() : nullptr;
    if (!renderer) {
        if (error)
            *error = QStringLiteral("the window has no scene graph yet");
        return false;
    }
    const bool software = renderer->graphicsApi() == QSGRendererInterface::Software;
    const RenderMode wanted = m_wayland ? RenderMode::WaylandSubsurface : software ? RenderMode::Software : RenderMode::OpenGL;

    if (m_display) {
        if (wanted != m_mode) {
            if (error)
                *error = QStringLiteral("all windows must use the same Qt Quick renderer");
            return false;
        }
        return true;
    }

    void *eglDisplay = nullptr;
    if (wanted == RenderMode::OpenGL) {
        if (renderer->graphicsApi() != QSGRendererInterface::OpenGL) {
            if (error)
                *error = QStringLiteral("Qt Quick must render with OpenGL ES or in software (QSG_RHI_BACKEND=opengl)");
            return false;
        }
#if QT_CONFIG(egl)
        auto *context = static_cast<QOpenGLContext *>(renderer->getResource(window, QSGRendererInterface::OpenGLContextResource));
        if (auto *egl = context ? context->nativeInterface<QNativeInterface::QEGLContext>() : nullptr)
            eglDisplay = egl->display();
#endif
        if (!eglDisplay) {
            if (error)
                *error = QStringLiteral("Qt's OpenGL context is not an EGL context");
            return false;
        }
    } else if (wanted == RenderMode::Software && qEnvironmentVariableIsEmpty("WEBKIT_SKIA_ENABLE_CPU_RENDERING")) {
        // The page process inherits this: it paints with Skia on the CPU
        // instead of trying a GPU the device does not have. It must be set
        // before the first page process starts.
        qputenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1");
    }

    QString displayError;
    m_display = createDisplay(wanted, eglDisplay, m_wayland.get(), &displayError);
    if (!m_display) {
        if (error)
            *error = displayError;
        return false;
    }
    m_mode = wanted;
    // WebKit takes the DRM device for its page processes from the primary
    // display, which is the first display created (WPEDisplay.cpp).
    if (wpe_display_get_primary() != m_display)
        qWarning("omaweb: another WPE display became primary; GPU frames may not work");

    prepare();
    return true;
}

void BrowserEngine::prepare()
{
    if (m_session)
        return;
    // WebKit decides between WPE Platform and the old libwpe API by whether
    // the WPEDisplay class exists (WPEUtilities.cpp, isUsingWPEPlatformAPI);
    // make sure it does before anything of WebKit's starts.
    g_type_class_unref(g_type_class_ref(WPE_TYPE_DISPLAY));
    const QString profile = qEnvironmentVariable("OMAWEB_PROFILE");
    const QString data = !profile.isEmpty() ? profile + QLatin1String("/data") : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/omaweb");
    const QString cache = !profile.isEmpty() ? profile + QLatin1String("/cache")
        : QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/omaweb");
    QDir().mkpath(data);
    QDir().mkpath(cache);
    bool explicitLimit = false;
    const unsigned limit = qgetenv("OMAWEB_MEM_LIMIT_MB").toUInt(&explicitLimit);
    if (explicitLimit ? limit > 0 : lowMemoryDevice()) {
        const qint64 bytes = physicalMemory();
        const bool small = bytes > 0 && bytes <= (qint64(1) << 30);
        auto *netMem = pressureSettings(small ? 64 : 96, 5);
        webkit_network_session_set_memory_pressure_settings(netMem);
        webkit_memory_pressure_settings_free(netMem);
        auto *webMem = pressureSettings(explicitLimit ? limit : (small ? 256 : 512), 3);
        m_context = WEBKIT_WEB_CONTEXT(g_object_new(WEBKIT_TYPE_WEB_CONTEXT, "memory-pressure-settings", webMem, nullptr));
        webkit_memory_pressure_settings_free(webMem);
    } else
        m_context = webkit_web_context_new();
    m_session = webkit_network_session_new(QFile::encodeName(data).constData(), QFile::encodeName(cache).constData());
    auto *cookies = webkit_network_session_get_cookie_manager(m_session);
    if (qgetenv("OMAWEB_EPHEMERAL_COOKIES") != "1")
        webkit_cookie_manager_set_persistent_storage(cookies, QFile::encodeName(data + QLatin1String("/cookies.sqlite")).constData(),
                                                    WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    if (const QString seed = qEnvironmentVariable("OMAWEB_SEED_COOKIES"); !seed.isEmpty())
        seedCookies(cookies, seed);
    // Berkay's choice: a document browser's cache, not a full web browser's.
    webkit_web_context_set_cache_model(m_context, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    startFilter(cache + QLatin1String("/filters"));
}

void BrowserEngine::seedCookies(WebKitCookieManager *manager, const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning("omaweb: cannot open cookie seed: %s", qPrintable(file.errorString()));
        return;
    }
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) {
        qWarning("omaweb: expected a JSON array in the cookie seed");
        return;
    }
    for (const auto &entry : doc.array()) {
        const auto obj = entry.toObject();
        const auto name = obj.value("name").toString().toUtf8();
        const auto domain = obj.value("domain").toString().toUtf8();
        if (name.isEmpty() || domain.isEmpty() || !obj.value("value").isString()) {
            qWarning("omaweb: skipping an incomplete seed cookie");
            continue;
        }
        const int days = obj.value("maxAgeDays").toInt(-1);
        const int maxAge = days < 0 ? -1 : int(qMin<qint64>(qint64(days) * 86400, std::numeric_limits<int>::max()));
        SoupCookie *cookie = soup_cookie_new(name, obj.value("value").toString().toUtf8(), domain,
                                             obj.value("path").toString(QStringLiteral("/")).toUtf8(), maxAge);
        if (!cookie)
            continue;
        soup_cookie_set_secure(cookie, obj.value("secure").toBool());
        const auto sameSite = obj.value("sameSite").toString().toLower();
        if (sameSite == QLatin1String("strict"))
            soup_cookie_set_same_site_policy(cookie, SOUP_SAME_SITE_POLICY_STRICT);
        else if (sameSite == QLatin1String("lax"))
            soup_cookie_set_same_site_policy(cookie, SOUP_SAME_SITE_POLICY_LAX);
        else if (sameSite == QLatin1String("none"))
            soup_cookie_set_same_site_policy(cookie, SOUP_SAME_SITE_POLICY_NONE);

        ++m_pendingCookies;
        webkit_cookie_manager_add_cookie(manager, cookie, nullptr, [](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<QPointer<BrowserEngine>> engine(static_cast<QPointer<BrowserEngine> *>(data));
            GError *error = nullptr;
            if (!webkit_cookie_manager_add_cookie_finish(WEBKIT_COOKIE_MANAGER(source), result, &error)) {
                qWarning("omaweb: could not add a seed cookie: %s", error->message);
                g_error_free(error);
            }
            if (*engine && !--(*engine)->m_pendingCookies)
                Q_EMIT (*engine)->cookiesSeeded();
        }, new QPointer<BrowserEngine>(this));
        soup_cookie_free(cookie);
    }
}

void BrowserEngine::startFilter(const QString &cache)
{
    m_filterStore = std::make_unique<WebKitFilterStore>(cache);
    m_filter = std::make_unique<FilterCache>(m_filterStore.get(), dataDir(), configDir() + QLatin1String("/filter-allowlist"));
    connect(m_filter.get(), &FilterCache::finished, this, [this](FilterCache::Status status) {
        if (status == FilterCache::Status::Failed)
            qWarning("omaweb: content filter unavailable: %s", qPrintable(m_filter->error()));
        Q_EMIT filterChanged();
    });
    m_filter->start();
}

} // namespace omaweb
