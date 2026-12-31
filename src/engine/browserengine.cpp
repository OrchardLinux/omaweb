#include "browserengine.h"

#include "../core/browsersettings.h"
#include "../core/devbuild.h"
#include "../core/pagehelpers.h"
#include "../core/storagequota.h"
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
#include <QDateTime>
#include <QFile>
#include <QOpenGLContext>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QStandardPaths>

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>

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
    , m_desktopPagesSetting(desktopPagesSetting())
{
    Q_ASSERT(!s_instance);
    s_instance = this;
}

BrowserEngine::~BrowserEngine()
{
    if (m_webGPUProbe) {
        g_signal_handlers_disconnect_matched(m_webGPUProbe, G_SIGNAL_MATCH_ID, g_signal_lookup("load-changed", WEBKIT_TYPE_WEB_VIEW), 0, nullptr, nullptr, nullptr);
        g_clear_object(&m_webGPUProbe);
    }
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

QStringList BrowserEngine::missingMediaPackages(bool recheck)
{
    const auto look = [] { return missingMediaPackagesIn(QStringLiteral(OMAWEB_GST_PLUGIN_DIR)); };
    static QStringList missing = look();
    if (recheck)
        missing = look();
    return missing;
}

// Phone pages by default on every device, tablets included: they are
// lighter in memory and on the GPU, which every Orchard device is short of
// (on a 2 GB iPad 5 a heavy game ran at 27 fps with its mobile page and 17
// with its desktop page, with about 200 MB more swap). The page options menu's
// per-site choice, or a hand-written "desktop-pages" file, gives desktop
// pages where someone wants them.
bool BrowserEngine::desktopPagesDefault() const
{
    return m_desktopPagesSetting.value_or(false);
}

bool BrowserEngine::desktopPages(const QString &host) const
{
    if (const auto chosen = m_desktopPages.choice(host))
        return *chosen;
    return desktopPagesDefault();
}

QByteArray BrowserEngine::userAgentFor(const QString &host) const
{
    // Developer builds: OMAWEB_UA=desktop|mobile, or a literal string.
    const QByteArray forced = OMAWEB_DEV_SWITCH("OMAWEB_UA");
    if (forced == "desktop")
        return desktopUserAgent();
    if (forced == "mobile")
        return mobileUserAgent();
    if (!forced.isEmpty())
        return forced;
    return desktopPages(host) ? desktopUserAgent() : mobileUserAgent();
}

// WebGPU needs a backend inside WebKit. Stock WPE 2.54 lists the WebGPU
// feature but has none: navigator.gpu exists and requestAdapter() gives
// null, so a menu row would do nothing. Orchard's wpewebkit (aarch64)
// loads wgpu-native for it, but whether a given WebKit was built with that
// backend, and whether the device's Vulkan driver then gives an adapter,
// only a page can tell. So a hidden page asks, once (probeWebGPU), and the
// answer is kept in the cache directory together with what it depends on:
// the WebKit library and wgpu-native, by path, size and change time. Where
// the feature or wgpu-native is missing (every 32-bit device, and aarch64
// without wgpu-native) nothing is probed at all.
static bool webGPUPossible()
{
    static const bool possible = [] {
        WebKitFeatureList *features = webkit_settings_get_all_features();
        const bool found = webkit_feature_list_find(features, "WebGPU") != nullptr;
        webkit_feature_list_unref(features);
        return found && QFileInfo::exists(QStringLiteral(OMAWEB_LIBDIR "/libwgpu_native.so.0"));
    }();
    return possible;
}

static QString fileStamp(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists())
        return QStringLiteral("-");
    return QStringLiteral("%1:%2:%3").arg(info.canonicalFilePath()).arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
}

// What the probe's answer depends on: the WebKit library this browser runs
// with and wgpu-native.
static QString webGPUProbeKey()
{
    Dl_info info {};
    const QString webkit = dladdr(reinterpret_cast<void *>(&webkit_get_major_version), &info) && info.dli_fname
        ? QFile::decodeName(info.dli_fname) : QString();
    return fileStamp(webkit) + QLatin1Char(' ') + fileStamp(QStringLiteral(OMAWEB_LIBDIR "/libwgpu_native.so.0"));
}

static QString webGPUProbeFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/omaweb/webgpu-probe");
}

bool BrowserEngine::webGPUAvailable()
{
    if (!m_webGPUAvailable) {
        if (!webGPUPossible()) {
            m_webGPUAvailable = false;
        } else {
            // "KEY yes|no" from an earlier probe; until there is one, no row.
            QFile file(webGPUProbeFile());
            const QString line = file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readLine(4096)).trimmed() : QString();
            const QString key = webGPUProbeKey();
            if (line.startsWith(key + QLatin1Char(' '))) {
                m_webGPUAvailable = line.mid(key.size() + 1) == QLatin1String("yes");
                m_webGPUProbeStarted = true; // already answered
            } else
                return false;
        }
    }
    return *m_webGPUAvailable;
}

void BrowserEngine::probeWebGPU()
{
    if (m_webGPUProbeStarted || !m_display || !m_session || webGPUAvailable() || !webGPUPossible())
        return;
    m_webGPUProbeStarted = true;
    WebKitSettings *settings = webkit_settings_new();
    WebKitFeatureList *features = webkit_settings_get_all_features();
    if (auto *feature = webkit_feature_list_find(features, "WebGPU"))
        webkit_settings_set_feature_enabled(settings, feature, TRUE);
    webkit_feature_list_unref(features);
    m_webGPUProbe = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", m_display, "web-context", m_context, "network-session", m_session, "settings", settings, nullptr));
    g_object_unref(settings);

    // At most 15 s: a slow first start of the GPU stack is no answer, and
    // nothing is kept, so the next launch asks again.
    QTimer::singleShot(15000, this, [this] { finishWebGPUProbe(std::nullopt); });

    // A secure context (localhost) without a request: navigator.gpu is only
    // there in one.
    g_signal_connect_data(m_webGPUProbe, "load-changed", G_CALLBACK(+[](WebKitWebView *view, WebKitLoadEvent event, QPointer<BrowserEngine> *engine) {
        if (event != WEBKIT_LOAD_FINISHED)
            return;
        webkit_web_view_call_async_javascript_function(view,
            "if (!navigator.gpu) return false;"
            "try { return !!(await navigator.gpu.requestAdapter()); } catch (e) { return false; }",
            -1, nullptr, nullptr, nullptr, nullptr,
            [](GObject *source, GAsyncResult *result, gpointer data) {
                std::unique_ptr<QPointer<BrowserEngine>> engine(static_cast<QPointer<BrowserEngine> *>(data));
                GError *error = nullptr;
                JSCValue *value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(source), result, &error);
                // An error (the page process died on the GPU stack) is a no.
                bool answer = false;
                if (value) {
                    answer = jsc_value_is_boolean(value) && jsc_value_to_boolean(value);
                    g_object_unref(value);
                }
                g_clear_error(&error);
                if (*engine)
                    (*engine)->finishWebGPUProbe(answer);
            }, new QPointer<BrowserEngine>(*engine));
    }), new QPointer<BrowserEngine>(this), +[](gpointer data, GClosure *) { delete static_cast<QPointer<BrowserEngine> *>(data); }, GConnectFlags(0));
    webkit_web_view_load_html(m_webGPUProbe, "<!doctype html>", "http://localhost/");
}

void BrowserEngine::finishWebGPUProbe(std::optional<bool> answer)
{
    if (!m_webGPUProbe)
        return;
    // Dropped from the event loop: this may run inside one of its callbacks.
    // Its page process ends with it.
    QMetaObject::invokeMethod(this, [view = std::exchange(m_webGPUProbe, nullptr)] {
        g_signal_handlers_disconnect_matched(view, G_SIGNAL_MATCH_ID, g_signal_lookup("load-changed", WEBKIT_TYPE_WEB_VIEW), 0, nullptr, nullptr, nullptr);
        g_object_unref(view);
    }, Qt::QueuedConnection);
    if (!answer)
        return;
    const QString path = webGPUProbeFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly)) {
        file.write((webGPUProbeKey() + (*answer ? QLatin1String(" yes\n") : QLatin1String(" no\n"))).toUtf8());
        file.commit();
    }
    m_webGPUAvailable = *answer;
    if (*answer)
        Q_EMIT webGPUAvailableChanged();
}

bool BrowserEngine::webGPU()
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

// Site storage limits, sized at startup from the data directory's volume so
// that site data never fills the disk: see storagequota.h for the rule and
// its numbers. Disk, not memory.
//
// Stock WPE 2.54 creates the network session's data manager itself and
// cannot pass it the ratios: there WebKit keeps its 1 GiB per site and
// nothing here runs (not even the walk over the data directory). A WPE
// whose WebKitNetworkSession has the two properties (Orchard's wpewebkit
// carries that patch) gets them at construction.
static WebKitNetworkSession *createNetworkSession(const QString &data, const QString &cache, bool appProfile)
{
    const QByteArray dataDir = QFile::encodeName(data);
    const QByteArray cacheDir = QFile::encodeName(cache);
    auto *sessionClass = G_OBJECT_CLASS(g_type_class_ref(WEBKIT_TYPE_NETWORK_SESSION));
    const bool takesRatios = g_object_class_find_property(sessionClass, "origin-storage-ratio")
        && g_object_class_find_property(sessionClass, "total-storage-ratio");
    g_type_class_unref(sessionClass);
    if (!takesRatios)
        return webkit_network_session_new(dataDir.constData(), cacheDir.constData());
    // The browser's own data directory holds the web apps' ones (apps/),
    // which count for their own sessions.
    const StorageVolume volume = storageVolume(data, appProfile ? QStringList() : QStringList {QStringLiteral("apps")});
    // Developer builds: OMAWEB_ORIGIN_STORAGE_RATIO, OMAWEB_TOTAL_STORAGE_RATIO.
    const StorageRatios ratios = storageRatios(volume, OMAWEB_DEV_SWITCH("OMAWEB_ORIGIN_STORAGE_RATIO"), OMAWEB_DEV_SWITCH("OMAWEB_TOTAL_STORAGE_RATIO"));
    return WEBKIT_NETWORK_SESSION(g_object_new(WEBKIT_TYPE_NETWORK_SESSION,
        "data-directory", dataDir.constData(), "cache-directory", cacheDir.constData(),
        "origin-storage-ratio", ratios.origin, "total-storage-ratio", ratios.total, nullptr));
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
    // WPE 2.54 BubblewrapLauncher binds /dev/v4l, /dev/video[0-9]+,
    // /dev/media[0-9]+ and /dev/v4l-subdev[0-9]+, while
    // webkit_web_context_add_path_to_sandbox rejects /dev/* paths. It omits
    // /run/udev, which libgstv4l2codecs' GUdevClient needs inside WPEWebProcess
    // to enumerate stateless V4L2 media and video decoders such as VXD390.
    if (QFileInfo::exists(QStringLiteral("/run/udev")))
        webkit_web_context_add_path_to_sandbox(m_context, "/run/udev", TRUE);
    m_session = createNetworkSession(data, cache, !m_profileSlug.isEmpty());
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
