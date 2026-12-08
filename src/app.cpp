#include "app.h"

#include <utility>
#include "fileicons.h"

#include "core/address.h"
#include "core/siteprefs.h"
#include "engine/browserengine.h"
#include "engine/webview.h"

#include <QGuiApplication>
#include <QQmlComponent>
#include <QJsonDocument>

namespace omaweb {

namespace {
App *s_app = nullptr;
}

App::App(QQmlEngine *engine, BrowserEngine *browser, bool controlEnabled, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
    , m_browser(browser)
    , m_controlEnabled(controlEnabled)
{
    m_policy.setResident(residentByDefault(configDir()));
    m_policy.setIdleTrimMs(qint64(idleTrimMinutesByDefault(BrowserEngine::lowMemoryDevice()) * 60000));
    connect(&m_policy, &ResidentPolicy::trimRequested, this, &App::trimHiddenPages);
    QGuiApplication::setQuitOnLastWindowClosed(!m_policy.resident());
}

bool App::subsurfacesEnabled() const
{
    return m_browser->wayland() != nullptr;
}

void App::setInstance(App *app)
{
    s_app = app;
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

void App::handleForwarded(const QStringList &arguments, const QString &token, SingleInstance::Respond respond)
{
    QString error;
    const auto options = parseOptions(arguments, &error);
    if (!options)
        return respond({2, QStringLiteral("omaweb: %1\n").arg(error)});
    if (options->control == ControlCommand::None)
        return respond(handle(*options, token));
#ifdef OMAWEB_DEVELOPER_BUILD
    // Control commands run JavaScript in the open page: developer builds
    // started with --enable-control only.
    if (!m_controlEnabled)
        return respond({2, QStringLiteral("control disabled\n")});

    if (options->control == ControlCommand::Navigate) {
        if (options->controlArgument.isEmpty())
            return respond({2, QStringLiteral("empty URL\n")});
        if (auto *window = ensureMainWindow()) {
            present(window);
            if (auto *view = viewOf(window)) {
                view->load(options->controlArgument);
                return respond({});
            }
        }
    }
    WebView *view = viewOf(m_main);
    if (!view)
        return respond({1, QStringLiteral("no main view\n")});
    if (options->control == ControlCommand::Info) {
        const auto json = QJsonDocument(view->infoSnapshot()).toJson(QJsonDocument::Compact);
        return respond({0, QString::fromUtf8(json) + QLatin1Char('\n')});
    }
    if (options->control == ControlCommand::Eval) {
        view->evaluateJavaScript(options->controlArgument, [respond](bool ok, const QString &result) {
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
    else if ((options.daemon || options.hidden) && uri.isEmpty()) {
        // Warm start: session, context and filter now; the page process
        // starts with the first window that is shown (it needs Qt's
        // renderer, see README "Resident mode").
        m_browser->prepare();
        updateVisibility();
    } else
        openInMain(uri);
    return {0, {}};
}

bool App::ready() const
{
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
    QQmlComponent component(m_engine);
    component.loadFromModule("Omaweb", "BrowserWindow");
    QObject *object = component.create();
    auto *window = qobject_cast<QQuickWindow *>(object);
    if (!window) {
        qWarning("omaweb: cannot create a window: %s", qPrintable(component.errorString()));
        delete object;
        return nullptr;
    }
    m_windows.append(window);
    connect(window, &QWindow::visibleChanged, this, &App::updateVisibility);
    connect(window, &QObject::destroyed, this, [this] {
        m_windows.removeAll(nullptr);
        updateVisibility();
    });
    if (WebView *view = viewOf(window))
        connect(view, &WebView::readyChanged, this, &App::updateVisibility);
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
        auto *connection = new QMetaObject::Connection;
        *connection = connect(window, &QQuickWindow::frameSwapped, this, [activate, connection] {
            QObject::disconnect(*connection);
            delete connection;
            activate();
        }, Qt::QueuedConnection);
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
    if (!uri.isEmpty())
        view->load(uri);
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
    bool hiddenPage = false;
    for (const QPointer<QQuickWindow> &window : std::as_const(m_windows)) {
        if (!window)
            continue;
        if (window->isVisible())
            ++visible;
        else if (WebView *view = viewOf(window); view && !view->trimmed())
            hiddenPage = true;
    }
    m_policy.setHasHiddenPage(hiddenPage);
    m_policy.setVisibleWindows(visible);
}

void App::trimHiddenPages()
{
    for (const QPointer<QQuickWindow> &window : std::as_const(m_windows)) {
        if (window && !window->isVisible()) {
            if (WebView *view = viewOf(window))
                view->trimWebProcess();
        }
    }
    updateVisibility();
}

bool App::hasIcon(const QString &nameOrMimeType)
{
    return !nameOrMimeType.isEmpty() && !FileIcons::lookup(nameOrMimeType).isNull();
}

} // namespace omaweb
