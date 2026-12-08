#include "browserengine.h"

#include "../core/browsersettings.h"
#include "../core/devbuild.h"
#include "webkitfilterstore.h"
#include "waylandsubsurface.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#ifdef OMAWEB_DEVELOPER_BUILD
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <libsoup/soup.h>
#include <limits>
#endif
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScreen>
#include <QStandardPaths>

#include <sys/statvfs.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace omaweb {

namespace {
BrowserEngine *s_instance = nullptr;
}

BrowserEngine *BrowserEngine::instance()
{
    return s_instance;
}

BrowserEngine::BrowserEngine(const QString &profileSlug, QObject *parent)
    : QObject(parent)
    , m_profileSlug(profileSlug)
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
    // A Safari-compatible Linux user agent string. YouTube treats WPE 2.54's own
    // Version/60.5, and any ARM Linux machine name, as a TV browser; a
    // macOS or Chrome string fails its playback attestation.
    return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15 "
           "(KHTML, like Gecko) Version/18.6 Safari/605.1.15";
}

static qint64 physicalMemory()
{
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && pageSize > 0 ? qint64(pages) * pageSize : 0;
}

QStringList BrowserEngine::missingMediaPackages()
{
    static const QStringList missing = [] {
        const std::pair<const char *, const char *> packages[] = {
            {"gst-plugins-base", "libgstopus.so"},
            {"gst-plugins-good", "libgstisomp4.so"},
            {"gst-plugins-bad", "libgstfdkaac.so"},
            {"gst-libav", "libgstlibav.so"},
        };
        QStringList list;
        for (const auto &[package, plugin] : packages) {
            if (!QFileInfo::exists(QStringLiteral(OMAWEB_GST_PLUGIN_DIR "/") + QLatin1String(plugin)))
                list.append(QLatin1String(package));
        }
        return list;
    }();
    return missing;
}

bool BrowserEngine::desktopPagesByDefault(QQuickWindow *window)
{
    // A tablet-sized screen (600 points on the short side, the bar's own
    // phone/tablet line) with the memory for desktop pages: more than the
    // 1 GiB devices, whose kernels report a little under 1 GiB.
    QScreen *screen = window ? window->screen() : nullptr;
    if (!screen || qMin(screen->size().width(), screen->size().height()) < 600)
        return false;
    return physicalMemory() > (qint64(3) << 29); // 1.5 GiB
}

bool BrowserEngine::desktopPages(QQuickWindow *window) const
{
    if (const auto chosen = desktopPagesSetting())
        return *chosen;
    return desktopPagesByDefault(window);
}

void BrowserEngine::setDesktopPages(bool desktop)
{
    if (!setDesktopPagesSetting(desktop))
        qWarning("omaweb: cannot save the desktop pages choice in %s", qPrintable(configDir()));
    Q_EMIT userAgentChanged();
}

QByteArray BrowserEngine::userAgentForWindow(QQuickWindow *window) const
{
    // Developer builds: OMAWEB_UA=desktop|mobile|auto, or a literal string.
    const QByteArray forced = OMAWEB_DEV_SWITCH("OMAWEB_UA");
    if (forced == "desktop")
        return desktopUserAgent();
    if (forced == "mobile")
        return mobileUserAgent();
    if (forced == "auto")
        return desktopPagesByDefault(window) ? desktopUserAgent() : mobileUserAgent();
    if (!forced.isEmpty())
        return forced;
    return desktopPages(window) ? desktopUserAgent() : mobileUserAgent();
}

// Stock WPE 2.54 lists the WebGPU feature too, but has no backend behind
// it: navigator.gpu stays empty. Orchard's wpewebkit loads wgpu-native for
// it, so its library being installed is the sign of a working WebGPU.
bool BrowserEngine::webGPUAvailable()
{
    static const bool available = [] {
        WebKitFeatureList *features = webkit_settings_get_all_features();
        const bool found = webkit_feature_list_find(features, "WebGPU") != nullptr;
        webkit_feature_list_unref(features);
        return found && QFileInfo::exists(QStringLiteral(OMAWEB_LIBDIR "/libwgpu_native.so.0"));
    }();
    return available;
}

bool BrowserEngine::webGPU() const
{
    // Developer builds: OMAWEB_WEBGPU=1 or 0 for measurements.
    const QByteArray forced = OMAWEB_DEV_SWITCH("OMAWEB_WEBGPU");
    if (forced == "1" || forced == "0")
        return forced == "1" && webGPUAvailable();
    return webGPUAvailable() && webGPUSetting();
}

bool BrowserEngine::setWebGPU(bool enabled)
{
    if (!setWebGPUSetting(enabled)) {
        // Nothing changes: the menu row keeps showing the saved state.
        qWarning("omaweb: cannot save the WebGPU choice in %s", qPrintable(configDir()));
        return false;
    }
    Q_EMIT webGPUChanged();
    return true;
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
    // Zink builds that know ZINK_IDLE_TRIM release idle buffer memory;
    // other drivers ignore it.
    if (!qEnvironmentVariableIsSet("ZINK_IDLE_TRIM") && OMAWEB_DEV_SWITCH("OMAWEB_ZINK_IDLE_TRIM") != "0")
        qputenv("ZINK_IDLE_TRIM", "1");
    // No multisampled Skia surfaces with at most 2 GiB.
    if (!qEnvironmentVariableIsSet("WEBKIT_SKIA_MSAA_SAMPLE_COUNT")) {
        const auto samples = OMAWEB_DEV_SWITCH("OMAWEB_SKIA_MSAA");
        if (samples == "4" || samples == "0")
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", samples);
        else if (samples.isEmpty() && lowMemoryDevice())
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", "0");
    }
    // One or two cores: no Skia display lists and one GPU painting thread.
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (cores > 0 && cores <= 2 && !qEnvironmentVariableIsSet("WEBKIT_SKIA_ENABLE_DDL")
        && OMAWEB_DEV_SWITCH("OMAWEB_SKIA_DDL_AUTO") != "1")
        qputenv("WEBKIT_SKIA_ENABLE_DDL", "0");
    if (!software && cores > 0 && cores <= 2 && !qEnvironmentVariableIsSet("WEBKIT_SKIA_GPU_PAINTING_THREADS")
        && OMAWEB_DEV_SWITCH("OMAWEB_SKIA_THREADS_AUTO") != "1")
        qputenv("WEBKIT_SKIA_GPU_PAINTING_THREADS", "1");
}

static WebKitMemoryPressureSettings *pressureSettings(unsigned limitMiB, double conservative, double strict, double interval)
{
    auto *settings = webkit_memory_pressure_settings_new();
    webkit_memory_pressure_settings_set_memory_limit(settings, limitMiB);
    webkit_memory_pressure_settings_set_kill_threshold(settings, 0);
    webkit_memory_pressure_settings_set_strict_threshold(settings, strict);
    webkit_memory_pressure_settings_set_conservative_threshold(settings, conservative);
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

QString BrowserEngine::profileDataDir() const
{
    // Developer builds: --profile keeps everything in its own directory.
    const QString profile = QString::fromLocal8Bit(OMAWEB_DEV_SWITCH("OMAWEB_PROFILE"));
    if (!profile.isEmpty())
        return profile + QLatin1String("/data");
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/omaweb");
    return m_profileSlug.isEmpty() ? base : base + QLatin1String("/apps/") + m_profileSlug;
}

QString BrowserEngine::profileCacheDir() const
{
    const QString profile = QString::fromLocal8Bit(OMAWEB_DEV_SWITCH("OMAWEB_PROFILE"));
    if (!profile.isEmpty())
        return profile + QLatin1String("/cache");
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/omaweb");
    return m_profileSlug.isEmpty() ? base : base + QLatin1String("/apps/") + m_profileSlug;
}

// Site storage limits, as shares of the data directory's volume. One site
// may keep up to a quarter of it (WebKit's default is 1 GiB, which a WebGL
// game's cached assets outgrow). Above half of it in all, WebKit starts
// evicting site data: that is an eviction threshold, not a reservation.
// Neither grant may leave less than a tenth of the volume, and at least
// 1 GiB, free: the shares shrink to the room that is left when the browser
// starts. Disk, not memory.
static constexpr double originStorageRatio = 0.25;
static constexpr double totalStorageRatio = 0.5;

// The largest share of the volume a grant may have without eating into the
// free-space reserve, or -1 when the volume cannot be read.
static double storageRoomRatio(const QString &directory)
{
    struct statvfs volume;
    if (statvfs(QFile::encodeName(directory).constData(), &volume) != 0 || !volume.f_blocks)
        return -1;
    const double capacity = double(volume.f_blocks) * volume.f_frsize;
    const double free = double(volume.f_bavail) * volume.f_frsize;
    const double reserve = qMax(capacity / 10, double(qint64(1) << 30));
    // A floor of 64 MiB, so a nearly full disk still lets sites keep a
    // little (0 would turn site storage off altogether).
    const double room = qMax(free - reserve, double(qint64(64) << 20));
    return qMin(1.0, room / capacity);
}

static double storageRatio(const QByteArray &forced, double fallback)
{
    bool ok = false;
    const double ratio = forced.toDouble(&ok);
    return ok && ratio >= 0 && ratio <= 1 ? ratio : fallback;
}

// Stock WPE 2.54 creates the network session's data manager itself and
// cannot pass it the ratios: there WebKit keeps its 1 GiB per site. A WPE
// whose WebKitNetworkSession has the two properties (Orchard's wpewebkit
// carries that patch) gets them at construction.
static WebKitNetworkSession *createNetworkSession(const QString &data, const QString &cache)
{
    const QByteArray dataDir = QFile::encodeName(data);
    const QByteArray cacheDir = QFile::encodeName(cache);
    auto *sessionClass = G_OBJECT_CLASS(g_type_class_ref(WEBKIT_TYPE_NETWORK_SESSION));
    const bool ratios = g_object_class_find_property(sessionClass, "origin-storage-ratio")
        && g_object_class_find_property(sessionClass, "total-storage-ratio");
    g_type_class_unref(sessionClass);
    if (!ratios)
        return webkit_network_session_new(dataDir.constData(), cacheDir.constData());
    double origin = originStorageRatio;
    double total = totalStorageRatio;
    if (const double room = storageRoomRatio(data); room >= 0) {
        origin = qMin(origin, room);
        total = qMin(total, room);
    }
    return WEBKIT_NETWORK_SESSION(g_object_new(WEBKIT_TYPE_NETWORK_SESSION,
        "data-directory", dataDir.constData(), "cache-directory", cacheDir.constData(),
        // Developer builds: OMAWEB_ORIGIN_STORAGE_RATIO, OMAWEB_TOTAL_STORAGE_RATIO.
        "origin-storage-ratio", storageRatio(OMAWEB_DEV_SWITCH("OMAWEB_ORIGIN_STORAGE_RATIO"), origin),
        "total-storage-ratio", storageRatio(OMAWEB_DEV_SWITCH("OMAWEB_TOTAL_STORAGE_RATIO"), total), nullptr));
}

// Cookies keep logins: the data directory is the user's alone (0700), and
// cookies.sqlite is created 0600 before WebKit opens it, so SQLite's journal
// and WAL files, which take the database file's mode, are 0600 too. Earlier
// installs, made under the default umask, are repaired.
static void protectCookieStore(const QString &data)
{
    ::chmod(QFile::encodeName(data).constData(), 0700);
    const QString store = data + QLatin1String("/cookies.sqlite");
    const int fd = ::open(QFile::encodeName(store).constData(), O_RDONLY | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0)
        ::close(fd);
    for (const char *suffix : {"", "-journal", "-wal", "-shm"})
        ::chmod(QFile::encodeName(store + QLatin1String(suffix)).constData(), 0600);
}

void BrowserEngine::prepare()
{
    if (m_session)
        return;
    // WebKit decides between WPE Platform and the old libwpe API by whether
    // the WPEDisplay class exists (WPEUtilities.cpp, isUsingWPEPlatformAPI);
    // make sure it does before anything of WebKit's starts.
    g_type_class_unref(g_type_class_ref(WPE_TYPE_DISPLAY));
    const QString data = profileDataDir();
    const QString cache = profileCacheDir();
    QDir().mkpath(data);
    protectCookieStore(data);
    QDir().mkpath(cache);
    bool explicitLimit = false;
    const unsigned limit = OMAWEB_DEV_SWITCH("OMAWEB_MEM_LIMIT_MB").toUInt(&explicitLimit);
    if (explicitLimit ? limit > 0 : lowMemoryDevice()) {
        const qint64 bytes = physicalMemory();
        const bool small = bytes > 0 && bytes <= (qint64(1) << 30);
        const double overridePoll = OMAWEB_DEV_SWITCH("OMAWEB_MEM_POLL_SECONDS").toDouble();
        const double poll = qIsFinite(overridePoll) && overridePoll > 0 ? overridePoll : 10.0;
        auto *netMem = pressureSettings(small ? 64 : 96, 0.60, 0.80, poll);
        webkit_network_session_set_memory_pressure_settings(netMem);
        webkit_memory_pressure_settings_free(netMem);
        auto *webMem = pressureSettings(explicitLimit ? limit : (small ? 384 : 768), 0.70, 0.88, poll);
        m_context = WEBKIT_WEB_CONTEXT(g_object_new(WEBKIT_TYPE_WEB_CONTEXT, "memory-pressure-settings", webMem, nullptr));
        webkit_memory_pressure_settings_free(webMem);
    } else
        m_context = webkit_web_context_new();
    m_session = createNetworkSession(data, cache);
    // Sites stay logged in across launches, like every other browser.
    if (OMAWEB_DEV_SWITCH("OMAWEB_EPHEMERAL_COOKIES") != "1") {
        webkit_cookie_manager_set_persistent_storage(webkit_network_session_get_cookie_manager(m_session),
                                                     QFile::encodeName(data + QLatin1String("/cookies.sqlite")).constData(),
                                                     WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    }
#ifdef OMAWEB_DEVELOPER_BUILD
    if (const QString seed = qEnvironmentVariable("OMAWEB_SEED_COOKIES"); !seed.isEmpty())
        seedCookies(webkit_network_session_get_cookie_manager(m_session), seed);
#endif
    // Berkay's choice: a document browser's cache, not a full web browser's.
    webkit_web_context_set_cache_model(m_context, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    startFilter(cache + QLatin1String("/filters"));
}

#ifdef OMAWEB_DEVELOPER_BUILD
// Developer builds: cookies for measurements on pages that need a login or
// a consent decision, from a JSON array of {name, value, domain, path,
// secure, sameSite, maxAgeDays}.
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
#endif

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
