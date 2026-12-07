// WebView: a Qt Quick item showing one WebKit page.
//
// This is the contract between the engine and the designed UI: the UI binds
// to these properties and calls these methods; everything below them (WPE,
// frames, input, the content filter, per-site JavaScript) stays here.
#pragma once

#include "wpeplatform.h"

#include <wpe/webkit.h>

#include <QAtomicInt>
#include <QImage>
#include <QPointer>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>
#include <QRegion>
#include <QSet>

#include <optional>

class QSGTexture;

namespace omaweb {

class BufferTileNode;

class WebView : public QQuickItem, public ViewSink
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString url READ url NOTIFY urlChanged)
    Q_PROPERTY(QString title READ title NOTIFY titleChanged)
    Q_PROPERTY(QString siteHost READ siteHost NOTIFY urlChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY historyChanged)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY historyChanged)
    // JavaScript on the current site (remembered per host).
    Q_PROPERTY(bool javascriptEnabled READ javascriptEnabled NOTIFY javascriptChanged)
    // Whether the content filter is attached to the current page.
    Q_PROPERTY(bool filterActive READ filterActive NOTIFY filterActiveChanged)
    // How frames reach the screen: "gpu-dmabuf", "software-shm",
    // "mixed-shm-on-gpu", "mixed-dmabuf-on-software", or "none" before the
    // first frame. "mixed" means a copy per frame; renderProblem says why.
    Q_PROPERTY(QString renderPath READ renderPath NOTIFY renderPathChanged)
    Q_PROPERTY(QString renderProblem READ renderProblem NOTIFY renderPathChanged)
    // The page process was stopped to save memory; showing the page again
    // reloads it (restore()).
    Q_PROPERTY(bool trimmed READ trimmed NOTIFY trimmedChanged)
    // A blank page has finished loading (the warm start is ready).
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)

public:
    explicit WebView(QQuickItem *parent = nullptr);
    ~WebView() override;

    QString url() const;
    QString title() const;
    QString siteHost() const;
    bool loading() const;
    double progress() const;
    bool canGoBack() const;
    bool canGoForward() const;
    bool javascriptEnabled() const;
    bool filterActive() const { return m_filterAttached; }
    QString renderPath() const { return m_renderPath; }
    QString renderProblem() const { return m_renderProblem; }
    bool trimmed() const { return m_trimmed; }
    bool ready() const { return m_ready; }

    // What was typed into an address field: a URL, a host or a search.
    Q_INVOKABLE void openAddress(const QString &text);
    Q_INVOKABLE void load(const QString &uri);
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void goForward();
    Q_INVOKABLE void reload();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void reloadOrStop();
    Q_INVOKABLE void toggleJavaScript();
    // Stop the page process (resident mode, memory pressure).
    Q_INVOKABLE void trimWebProcess();
    // Bring a trimmed page back (reloads the last address).
    Q_INVOKABLE void restore();
    // Suspend the content filter on this view (diagnostics).
    Q_INVOKABLE void setFilterSuspended(bool suspended);

Q_SIGNALS:
    void urlChanged();
    void titleChanged();
    void loadingChanged();
    void progressChanged();
    void historyChanged();
    void javascriptChanged();
    void filterActiveChanged();
    void renderPathChanged();
    void trimmedChanged();
    void readyChanged();
    void loadFailed(const QString &uri, const QString &message);
    // The page process ended (trimmed or crashed); restore() reloads.
    void webProcessTerminated();

protected:
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override;
    void releaseResources() override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    void componentComplete() override;

    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hoverMoveEvent(QHoverEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void touchEvent(QTouchEvent *event) override;
    void touchUngrabEvent() override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

    // ViewSink
    bool renderBuffer(WPEBuffer *buffer, const WPERectangle *damage, guint nDamage) override;
    void setCursorName(const char *name) override;
    void imeFocusIn(WPEInputMethodContext *context) override;
    void imeFocusOut(WPEInputMethodContext *context) override;
    void imeCursorArea(int x, int y, int width, int height) override;
    void imeSurrounding(const QString &text, int cursor, int anchor) override;
    void imeReset() override;

private:
    void attachToWindow(QQuickWindow *window);
    void createWebView();
    void destroyWebView();
    void connectSignals();
    WPEView *wpeView() const;
    WebKitSettings *settings() const;

    void updateMapped();
    void updateSize();
    void applyPageCache();
    void applyFilter(const QString &host);
    void applyJavaScriptFor(const QString &host);
    void frameShown();
    void setRenderPath(const QString &path, const QString &problem = {});
    void sendKey(QKeyEvent *event, bool press);

    // WebKit signal handlers.
    static gboolean onDecidePolicy(WebKitWebView *, WebKitPolicyDecision *, WebKitPolicyDecisionType, WebView *);
    static void onLoadChanged(WebKitWebView *, WebKitLoadEvent, WebView *);
    static gboolean onLoadFailed(WebKitWebView *, WebKitLoadEvent, const char *, GError *, WebView *);
    static WebKitWebView *onCreate(WebKitWebView *, WebKitNavigationAction *, WebView *);
    static void onWebProcessTerminated(WebKitWebView *, WebKitWebProcessTerminationReason, WebView *);

    WebKitWebView *m_webView = nullptr;
    WebKitUserContentManager *m_contentManager = nullptr;
    QPointer<QQuickWindow> m_window;
    QString m_pendingUri;
    bool m_ready = false;
    bool m_trimmed = false;
    QString m_trimmedUri;
    bool m_filterAttached = false;
    bool m_filterSuspended = false;
    QString m_filterHost;
    bool m_mapped = false;
    bool m_pageCacheDefault = true;

    // Frames. GUI thread: m_pending (WebKit's newest frame, not yet in the
    // scene graph), m_committed (on screen). The render thread moves
    // m_pending to m_inFlight during sync, while the GUI thread is blocked;
    // after the swap the GUI thread acks it (frameShown).
    WPEBuffer *m_pending = nullptr;
    WPEBuffer *m_inFlight = nullptr;
    WPEBuffer *m_committed = nullptr;
    QRegion m_pendingDamage; // logical pixels; empty = everything
    QAtomicInt m_ackQueued;
    QString m_renderPath = QStringLiteral("none");
    QString m_renderProblem;
    bool m_warnedMixed = false;

    // Render-thread state (touched only in updatePaintNode/releaseResources).
    unsigned m_textureId = 0;
    QSGTexture *m_texture = nullptr;
    QSize m_textureSize;
    bool m_textureNative = false; // wraps our EGLImage texture (not an upload)
    bool m_textureOpaque = false;
    QImage m_frameImage; // software: wraps the shared memory, no copy

    // Input method.
    WPEInputMethodContext *m_imContext = nullptr;
    QRectF m_imCursor;
    QString m_imSurrounding;
    int m_imCursorPos = 0;
    int m_imAnchorPos = 0;

    std::optional<QPointF> m_lastPointer;
    QSet<int> m_touchIds; // touch points WebKit currently knows as down
};

} // namespace omaweb
