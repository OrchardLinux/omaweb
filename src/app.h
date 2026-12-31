// The browser process: windows, forwarded command lines, resident mode.
#pragma once

#include "browser.h"
#include "core/devbuild.h"
#include "core/residentpolicy.h"
#include <memory>

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <QQuickWindow>

namespace omaweb {

class BrowserEngine;
class WebView;
class WaylandDisplay;

class App : public QObject, public Browser
{
    Q_OBJECT
    QML_NAMED_ELEMENT(OmawebApp)
    QML_SINGLETON

    Q_PROPERTY(bool resident READ resident NOTIFY residentChanged)
    Q_PROPERTY(bool appMode READ appMode CONSTANT)
    Q_PROPERTY(QString appTitle READ appTitle CONSTANT)
    Q_PROPERTY(bool subsurfacesEnabled READ subsurfacesEnabled CONSTANT)
    Q_PROPERTY(bool eagerPopups READ eagerPopups CONSTANT)
    Q_PROPERTY(bool barLayer READ barLayer CONSTANT)
    // Tests (CI's pictures, a developer build): OMAWEB_TEST_COLLAPSE=0..1
    // holds the phone bar at that point of its collapse; -1 (unset) leaves
    // it to scrolling.
    Q_PROPERTY(double testCollapse READ testCollapse CONSTANT)
    // Tests (CI's pictures, a developer build): OMAWEB_TEST_SHOW opens one
    // of the designed states over the page: "page-options", "clear-all",
    // "fullscreen", "fullscreen-dimmed", "codecs", "codecs-installed".
    Q_PROPERTY(QString testShow READ testShow CONSTANT)

public:
    explicit App(const Options &startup);
    ~App() override;
    static App *create(QQmlEngine *, QJSEngine *);

    bool resident() const { return m_policy.resident(); }
    bool appMode() const { return m_appMode; }
    QString appTitle() const { return m_appTitle; }
    bool subsurfacesEnabled() const;
    static bool eagerPopups() { return OMAWEB_DEV_SWITCH("OMAWEB_EAGER_POPUPS") == "1"; }
    static bool barLayer()
    {
        return OMAWEB_DEV_SWITCH("OMAWEB_BAR_LAYER") == "1" && QQuickWindow::graphicsApi() == QSGRendererInterface::OpenGL;
    }
    static double testCollapse()
    {
        bool ok = false;
        const double value = OMAWEB_DEV_SWITCH("OMAWEB_TEST_COLLAPSE").toDouble(&ok);
        return ok ? qBound(0.0, value, 1.0) : -1.0;
    }

    static QString testShow() { return QString::fromUtf8(OMAWEB_DEV_SWITCH("OMAWEB_TEST_SHOW")); }

    // Handles a command line, our own or a forwarded one, with the XDG
    // activation token of the launch it came from (empty: none).
    SingleInstance::Reply handle(const Options &options, const QString &activationToken);
    void dispatch(const Options &options, const QString &token, SingleInstance::Respond respond) override;

    // The system is short of memory (GMemoryMonitor): hidden pages go.
    void memoryPressure() { m_policy.memoryPressure(); }

    // --quit, SIGTERM, SIGINT or SIGHUP: every window goes, resident or
    // not, and with them WebKit's processes; then the event loop ends.
    void quitAll() override;

    // Whether the icon theme has an icon for this name or MIME type (the
    // UI then asks image://fileicons for it, else draws a line glyph).
    Q_INVOKABLE static bool hasIcon(const QString &nameOrMimeType);

    // The window asks whether closing should only hide it.
    Q_INVOKABLE bool hideOnClose(QQuickWindow *window) const;

Q_SIGNALS:
    void residentChanged();

private:
    QQuickWindow *createWindow();
    QQuickWindow *ensureMainWindow();
    WebView *viewOf(QQuickWindow *window) const;
    void present(QQuickWindow *window);
    void openInMain(const QString &uri);
    void openNewWindow(const QString &uri);
    void updateVisibility();
    void trimHiddenPages();
    bool ready() const;
    void setResident(bool resident);

    void configureRenderer();
    void startEngine();
    void releaseEngine();
    const QString m_profileSlug;
    // Qt owns one Wayland connection for the life of QGuiApplication.
    std::unique_ptr<WaylandDisplay> m_wayland;
    std::unique_ptr<BrowserEngine> m_browser;
    std::unique_ptr<QQmlEngine> m_engine;
    const bool m_controlEnabled;
    ResidentPolicy m_policy;
    QPointer<QQuickWindow> m_main;
    QList<QPointer<QQuickWindow>> m_windows;
    QString m_restoreUri;
    QString m_activationToken; // the current launch's, for present()
    const bool m_appMode;
    const QString m_appTitle;
};

} // namespace omaweb
