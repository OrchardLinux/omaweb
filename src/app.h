// The browser process: windows, forwarded command lines, resident mode.
#pragma once

#include "core/options.h"
#include "core/residentpolicy.h"
#include "core/singleinstance.h"

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlEngine>
#include <QtQml/qqmlregistration.h>
#include <QQuickWindow>

namespace omaweb {

class BrowserEngine;
class WebView;

class App : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(OmawebApp)
    QML_SINGLETON

    Q_PROPERTY(bool resident READ resident NOTIFY residentChanged)

public:
    App(QQmlEngine *engine, BrowserEngine *browser, QObject *parent = nullptr);
    static App *create(QQmlEngine *, QJSEngine *);
    static void setInstance(App *app);

    bool resident() const { return m_policy.resident(); }

    // Handles a command line, our own or a forwarded one.
    SingleInstance::Reply handle(const QStringList &arguments);

    // The system is short of memory (GMemoryMonitor): hidden pages go.
    void memoryPressure() { m_policy.memoryPressure(); }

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
    void quitAll();
    void updateVisibility();
    void trimHiddenPages();
    bool ready() const;
    void setResident(bool resident);

    QQmlEngine *m_engine;
    BrowserEngine *m_browser;
    ResidentPolicy m_policy;
    QPointer<QQuickWindow> m_main;
    QList<QPointer<QQuickWindow>> m_windows;
};

} // namespace omaweb
