#include "browserengine.h"

#include "webkitfilterstore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QOpenGLContext>
#include <QQuickWindow>
#include <QSGRendererInterface>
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

const char *BrowserEngine::mobileUserAgent()
{
    // Berkay Kösebay's choice (omarchy-a#193): sites send their light
    // mobile pages.
    return "Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) "
           "AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 "
           "Mobile/15E148 Safari/604.1";
}

bool BrowserEngine::lowMemoryDevice()
{
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGE_SIZE);
    if (pages <= 0 || pageSize <= 0)
        return false;
    return qint64(pages) * pageSize <= qint64(1) << 30;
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

bool BrowserEngine::ensureDisplay(QQuickWindow *window, QString *error)
{
    QSGRendererInterface *renderer = window ? window->rendererInterface() : nullptr;
    if (!renderer) {
        if (error)
            *error = QStringLiteral("the window has no scene graph yet");
        return false;
    }
    const bool software = renderer->graphicsApi() == QSGRendererInterface::Software;
    const RenderMode wanted = software ? RenderMode::Software : RenderMode::OpenGL;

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
    } else if (qEnvironmentVariableIsEmpty("WEBKIT_SKIA_ENABLE_CPU_RENDERING")) {
        // The page process inherits this: it paints with Skia on the CPU
        // instead of trying a GPU the device does not have. It must be set
        // before the first page process starts.
        qputenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1");
    }

    QString displayError;
    m_display = createDisplay(wanted, eglDisplay, &displayError);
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
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/omaweb");
    return m_profileSlug.isEmpty() ? base : base + QLatin1String("/apps/") + m_profileSlug;
}

QString BrowserEngine::profileCacheDir() const
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/omaweb");
    return m_profileSlug.isEmpty() ? base : base + QLatin1String("/apps/") + m_profileSlug;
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
    QDir().mkpath(cache);
    m_session = webkit_network_session_new(QFile::encodeName(data).constData(), QFile::encodeName(cache).constData());
    m_context = webkit_web_context_new();
    // Berkay's choice: a document browser's cache, not a full web browser's.
    webkit_web_context_set_cache_model(m_context, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);
    startFilter();
}

void BrowserEngine::startFilter()
{
    const QString cache = profileCacheDir() + QLatin1String("/filters");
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
