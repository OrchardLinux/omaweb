#include "app.h"

#include "fileicons.h"

#include "core/address.h"
#include "core/runtime.h"
#include "core/siteprefs.h"
#include "engine/browserengine.h"
#include "engine/webview.h"
#include "engine/waylandsubsurface.h"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QIcon>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QTimer>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <QQmlComponent>
#include <QJsonDocument>
#include <utility>

namespace omaweb {

namespace {
App *s_app = nullptr;
}

extern "C" Q_DECL_EXPORT Browser *omawebCreateBrowser(const Options &startup)
{
    return new App(startup);
}

App::App(const Options &startup)
    : m_profileSlug(startup.appSlug())
    , m_controlEnabled(startup.enableControl)
    , m_appMode(startup.appMode)
    , m_appTitle(startup.title.isEmpty() ? QStringLiteral("Omaweb") : startup.title)
{
    s_app = this;
    configureRenderer();
    m_policy.setResident(startup.wantsResident() || residentByDefault(configDir()));
    m_policy.setIdleTrimMs(qint64(startup.idleTrimMinutes.value_or(idleTrimMinutesByDefault(devicePolicy().lowMemory)) * 60000));
    connect(&m_policy, &ResidentPolicy::trimRequested, this, &App::trimHiddenPages, Qt::QueuedConnection);
    QGuiApplication::setQuitOnLastWindowClosed(!m_policy.resident());

    if (auto *monitor = g_memory_monitor_dup_default()) {
        g_signal_connect(monitor, "low-memory-warning", G_CALLBACK(+[](GMemoryMonitor *, GMemoryMonitorWarningLevel, App *app) {
            app->memoryPressure();
        }), this);
        connect(this, &QObject::destroyed, [monitor, this] {
            g_signal_handlers_disconnect_by_data(monitor, this);
            g_object_unref(monitor);
        });
    }
#ifdef OMAWEB_DEVELOPER_BUILD
    // Tests (CI's smoke run, a developer build): OMAWEB_SCREENSHOT=FILE saves
    // the first window OMAWEB_SCREENSHOT_DELAY seconds (default 10) after
    // start, then quits.
    if (const QString shot = qEnvironmentVariable("OMAWEB_SCREENSHOT"); !shot.isEmpty()) {
        // ... and says whether its desktop entry's icon is found (in
        // hicolor where no icon theme is set, as headless).
        fprintf(stderr, "omaweb test: icon theme '%s', paths %s\n", qPrintable(QIcon::themeName()),
            qPrintable(QIcon::themeSearchPaths().join(QLatin1Char(':'))));
        // Headless there is no desktop platform theme to name the XDG icon
        // directories; add them as it does.
        QStringList paths = QIcon::themeSearchPaths();
        for (const QString &dir : QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation))
            if (!paths.contains(dir + QLatin1String("/icons")))
                paths.append(dir + QLatin1String("/icons"));
        QIcon::setThemeSearchPaths(paths);
        if (QIcon::themeName().isEmpty())
            QIcon::setThemeName(QStringLiteral("hicolor"));
        fprintf(stderr, "omaweb test: icon %s\n",
            QIcon::fromTheme(QStringLiteral("omarchy-browser")).isNull() ? "missing" : "found");
        const int delay = qEnvironmentVariableIsSet("OMAWEB_SCREENSHOT_DELAY") ? qEnvironmentVariableIntValue("OMAWEB_SCREENSHOT_DELAY") : 10;
        QTimer::singleShot(delay * 1000, this, [shot] {
            int status = 1;
            for (QWindow *window : QGuiApplication::topLevelWindows()) {
                auto *quick = qobject_cast<QQuickWindow *>(window);
                if (quick && quick->isVisible()) {
                    status = quick->grabWindow().save(shot) ? 0 : 1;
                    break;
                }
            }
            QCoreApplication::exit(status);
        });
    }
#endif
}

App::~App()
{
    releaseEngine();
    s_app = nullptr;
}

// Qt Quick's backend and surface defaults are application-wide. Choose
// once, before the first window, even if we later drop every scene graph.
void App::configureRenderer()
{
    const bool software = qgetenv("OMAWEB_RENDERER") == "software" || qgetenv("QT_QUICK_BACKEND") == "software";
    const auto forceSoftwareGL = qgetenv("LIBGL_ALWAYS_SOFTWARE").toLower();
    const bool cpuGL = forceSoftwareGL == "1" || forceSoftwareGL == "yes" || forceSoftwareGL == "y"
        || forceSoftwareGL == "true" || forceSoftwareGL == "t";
    if (!cpuGL && !software && qgetenv("OMAWEB_RENDERER") != "opengl"
        && OMAWEB_DEV_SWITCH("OMAWEB_WAYLAND_SUBSURFACE") != "0" && OMAWEB_DEV_SWITCH("OMAWEB_SCREENSHOT").isEmpty()
        && qgetenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING") != "1")
        m_wayland = WaylandDisplay::probe();
    if (m_wayland) {
        QQuickWindow::setDefaultAlphaBuffer(true);
        qInfo("omaweb: Wayland DMA-BUF subsurfaces with software Qt chrome");
    }
    if (!m_wayland && !software && OMAWEB_DEV_SWITCH("OMAWEB_GL_DEPTH_STENCIL") != "1") {
        // The opaque window clips only axis-aligned rectangles.
        auto format = QSurfaceFormat::defaultFormat();
        format.setDepthBufferSize(0);
        format.setStencilBufferSize(0);
        format.setAlphaBufferSize(0);
        format.setSamples(0);
        QSurfaceFormat::setDefaultFormat(format);
        // Qt Quick also uses this flag to allocate the RHI swapchain's
        // depth/stencil renderbuffer and to select its 2D painter order.
        qputenv("QSG_NO_DEPTH_BUFFER", "1");
        QQuickWindow::setDefaultAlphaBuffer(false);
    }
    // QML's JavaScript runs in the interpreter: no JIT code pages.
    if (qEnvironmentVariableIsEmpty("QV4_FORCE_INTERPRETER") && OMAWEB_DEV_SWITCH("OMAWEB_QML_JIT") != "1")
        qputenv("QV4_FORCE_INTERPRETER", "1");
    QQuickWindow::setGraphicsApi((software || m_wayland) ? QSGRendererInterface::Software : QSGRendererInterface::OpenGL);
}

void App::startEngine()
{
    m_browser = std::make_unique<BrowserEngine>(m_profileSlug, m_wayland.get());
    // Overlap cached filter loading with construction of the first window.
    connect(m_browser.get(), &BrowserEngine::downloadsChanged, this, &App::updateVisibility);
    m_browser->prepare();
    m_engine = std::make_unique<QQmlApplicationEngine>();
    m_engine->addImageProvider(QStringLiteral("fileicons"), new FileIcons);
    m_engine->addImageProvider(QStringLiteral("lucide"), new LucideIcons);
}

bool App::subsurfacesEnabled() const
{
    return m_wayland != nullptr;
}

App *App::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_app, QJSEngine::CppOwnership);
    return s_app;
}

void App::setResident(bool resident)
{
    if (resident == m_policy.resident())
        return;
    m_policy.setResident(resident);
    QGuiApplication::setQuitOnLastWindowClosed(!resident);
    Q_EMIT residentChanged();
}

bool App::hideOnClose(QQuickWindow *window) const
{
    return m_policy.resident() && window == m_main;
}

void App::dispatch(const Options &options, const QString &token, SingleInstance::Respond respond)
{
    if (options.control == ControlCommand::None) {
        // An open acknowledges acceptance. Do not make the forwarding
        // client wait for WebKit and QML to start on a slow device.
        if (!m_engine && !options.help && !options.ping && !options.quit && !options.startsHidden()) {
            respond({});
            handle(options, token);
            return;
        }
        return respond(handle(options, token));
    }
#ifdef OMAWEB_DEVELOPER_BUILD
    // Control commands run JavaScript in the open page: developer builds
    // started with --enable-control only.
    if (!m_controlEnabled)
        return respond({2, QStringLiteral("control disabled\n")});

    if (options.control == ControlCommand::Navigate) {
        if (options.controlArgument.isEmpty())
            return respond({2, QStringLiteral("empty URL\n")});
        if (auto *window = ensureMainWindow()) {
            m_activationToken = token;
            m_restoreUri.clear();
            present(window);
            if (auto *view = viewOf(window)) {
                view->load(options.controlArgument);
                return respond({});
            }
        }
    }
    WebView *view = viewOf(m_main);
    if (!view)
        return respond({1, QStringLiteral("no main view\n")});
    if (options.control == ControlCommand::Info) {
        const auto json = QJsonDocument(view->infoSnapshot()).toJson(QJsonDocument::Compact);
        return respond({0, QString::fromUtf8(json) + QLatin1Char('\n')});
    }
    if (options.control == ControlCommand::Eval) {
        view->evaluateJavaScript(options.controlArgument, [respond](bool ok, const QString &result) {
            respond({ok ? 0 : 1, result + QLatin1Char('\n')});
        });
    }
#else
    respond({2, QStringLiteral("control disabled\n")});
#endif
}

SingleInstance::Reply App::handle(const Options &options, const QString &activationToken)
{
    m_activationToken = activationToken;
    if (options.help)
        return {0, usageText()};
    if (options.quit) {
        quitAll();
        return {0, {}};
    }
    if (options.idleTrimMinutes)
        m_policy.setIdleTrimMs(qint64(*options.idleTrimMinutes * 60000));
    if (options.wantsResident())
        setResident(true);
    if (options.ping)
        return {ready() ? 0 : 1, {}};

    const QString target = options.target();
    const QString uri = target.isEmpty() ? QString() : addressToUri(target);
    if (options.newWindow)
        openNewWindow(uri);
    else if (!options.startsHidden())
        openInMain(uri);
    return {0, {}};
}

bool App::ready() const
{
    if (!m_browser)
        return true;
    if (!m_browser->prepared() || !m_browser->filter() || !m_browser->filter()->done())
        return false;
#ifdef OMAWEB_DEVELOPER_BUILD
    if (!m_browser->cookiesReady())
        return false;
#endif
    WebView *view = m_main ? viewOf(m_main) : nullptr;
    return !view || !view->loading();
}

QQuickWindow *App::createWindow()
{
    if (!m_engine)
        startEngine();
    QQmlComponent component(m_engine.get());
    component.loadFromModule("Omaweb", "BrowserWindow");
    QObject *object = component.create();
    auto *window = qobject_cast<QQuickWindow *>(object);
    if (!window) {
        qWarning("omaweb: cannot create a window: %s", qPrintable(component.errorString()));
        delete object;
        updateVisibility();
        return nullptr;
    }
    // Drop the scene graph's imported textures on hide. The committed
    // buffer can still be rebound on a warm show without a new page frame.
    if (devicePolicy().small)
        window->setPersistentSceneGraph(false);
    m_windows.append(window);
    connect(window, &QWindow::visibleChanged, this, &App::updateVisibility);
    connect(window, &QObject::destroyed, this, [this] {
        m_windows.removeAll(nullptr);
        updateVisibility();
    });
    if (WebView *view = viewOf(window))
        connect(view, &WebView::codecStateChanged, this, &App::updateVisibility);
    return window;
}

WebView *App::viewOf(QQuickWindow *window) const
{
    return window ? qobject_cast<WebView *>(window->property("webView").value<QObject *>()) : nullptr;
}

QQuickWindow *App::ensureMainWindow()
{
    if (!m_main)
        m_main = createWindow();
    return m_main;
}

void App::present(QQuickWindow *window)
{
    // On Wayland only the compositor raises a window, and labwc does it for
    // a launch's xdg-activation token: Qt's requestActivate() hands the
    // compositor the one in XDG_ACTIVATION_TOKEN (and clears it). A cold
    // start has the launcher's there already; a forwarded launch's comes over
    // the hand-over socket. It is asked again once the window has drawn its
    // first frame, for a window that was not mapped yet.
    const QString token = std::exchange(m_activationToken, QString());
    auto activate = [window, token] {
        if (!token.isEmpty())
            qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
        window->raise();
        window->requestActivate();
    };
    const bool wasShown = window->isVisible();
    window->showMaximized();
    activate();
    if (!wasShown && !token.isEmpty()) {
        connect(window, &QQuickWindow::frameSwapped, window, activate, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    }
}

void App::openInMain(const QString &uri)
{
    QQuickWindow *window = ensureMainWindow();
    if (!window)
        return;
    present(window);
    WebView *view = viewOf(window);
    if (!view)
        return;
    // In --app mode, re-launching an already-loaded app brings it to the front
    // without losing the user's place (unless it was trimmed while hidden).
    if (m_appMode && !view->trimmed() && !view->url().isEmpty() && view->url() != QLatin1String("about:blank"))
        return;
    // An empty window opens with the address field focused. Omaweb only
    // focuses it; Omarchy A's keyboard service decides to show the
    // on-screen keyboard for a focused text field.
    const QString restore = std::exchange(m_restoreUri, QString());
    if (!uri.isEmpty())
        view->load(uri);
    else if (!restore.isEmpty() && restore != QLatin1String("about:blank"))
        view->load(restore);
    else if (view->trimmed())
        view->restore();
    else if (!m_appMode && (view->url().isEmpty() || view->url() == QLatin1String("about:blank")))
        QMetaObject::invokeMethod(window, "focusAddress");
}

void App::openNewWindow(const QString &uri)
{
    if (!m_main) {
        openInMain(uri);
        return;
    }
    QQuickWindow *window = createWindow();
    if (!window)
        return;
    window->setProperty("closeDestroys", true);
    present(window);
    if (WebView *view = viewOf(window); view && !uri.isEmpty())
        view->load(uri);
    else
        QMetaObject::invokeMethod(window, "focusAddress");
}

void App::quitAll()
{
    setResident(false);
    for (const QPointer<QQuickWindow> &window : std::as_const(m_windows)) {
        if (window)
            window->deleteLater();
    }
    QMetaObject::invokeMethod(qApp, &QCoreApplication::quit, Qt::QueuedConnection);
}

void App::updateVisibility()
{
    int visible = 0;
    bool busy = m_browser && m_browser->hasDownloads();
    for (const auto &window : std::as_const(m_windows)) {
        if (!window)
            continue;
        if (window->isVisible())
            ++visible;
        if (auto *view = viewOf(window); view && view->codecState() == QLatin1String("installing"))
            busy = true;
    }
    if (m_browser && m_browser->display())
        setScreenVisible(m_browser->display(), visible > 0);
    m_policy.setVisibleWindows(visible);
    // A failed window creation or a terminated page can still own a session.
    m_policy.setHasHiddenPage(m_engine && !visible);
    m_policy.setBusy(busy);
}

void App::trimHiddenPages()
{
    // Queued out of GLib/Qt callbacks. An open or download may have won.
    if (!m_policy.canTrim() || !resident())
        return;
    if (auto *view = viewOf(m_main))
        m_restoreUri = view->resumeUri();
    releaseEngine();
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

void App::releaseEngine()
{
    m_policy.setHasHiddenPage(false);
    const auto windows = std::exchange(m_windows, {});
    for (const auto &window : windows) {
        if (window) {
            window->disconnect(this);
            if (auto *view = viewOf(window); view && !window->isVisible())
                view->trimWebProcess();
            delete window.data();
        }
    }
    // Destroy the entire JS heap and component cache after their last user.
    m_engine.reset();
    m_browser.reset();
}

bool App::hasIcon(const QString &nameOrMimeType)
{
    return !nameOrMimeType.isEmpty() && !FileIcons::lookup(nameOrMimeType).isNull();
}

} // namespace omaweb
