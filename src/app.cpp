#include "app.h"
#include "fileicons.h"

#include "core/address.h"
#include "core/siteprefs.h"
#include "engine/browserengine.h"
#include "engine/webview.h"

#include <QGuiApplication>
#include <QQmlComponent>

namespace omaweb {

namespace {
App *s_app = nullptr;
}

App::App(QQmlEngine *engine, BrowserEngine *browser, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
    , m_browser(browser)
{
    m_policy.setResident(residentByDefault(configDir()));
    m_policy.setIdleTrimMs(qint64(idleTrimMinutesByDefault() * 60000));
    connect(&m_policy, &ResidentPolicy::trimRequested, this, &App::trimHiddenPages);
    QGuiApplication::setQuitOnLastWindowClosed(!m_policy.resident());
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

SingleInstance::Reply App::handle(const QStringList &arguments)
{
    QString error;
    const std::optional<Options> parsed = parseOptions(arguments, &error);
    if (!parsed)
        return {2, QStringLiteral("omaweb: %1\n").arg(error)};
    const Options &options = *parsed;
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
    window->showMaximized();
    window->raise();
    window->requestActivate();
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
    // An empty window shows the bare field, not focused: the keyboard
    // comes up only when the field is tapped (the launcher's rule).
    if (!uri.isEmpty())
        view->load(uri);
    else if (view->trimmed())
        view->restore();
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
