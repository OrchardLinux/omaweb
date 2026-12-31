// WebView: a Qt Quick item showing one WebKit page.
//
// This is the contract between the engine and the designed UI: the UI binds
// to these properties and calls these methods; everything below them (WPE,
// frames, input, the content filter, per-site JavaScript) stays here.
#pragma once

#include "../core/devbuild.h"
#include "../core/pagehelpers.h"
#include "wpeplatform.h"

#include <wpe/webkit.h>

#include <QAtomicInt>
#include <QImage>
#include <QJsonObject>
#include <QPointer>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>
#include <QRegion>
#include <QSet>
#include <QTimer>
#include <QVariantList>

#include <functional>
#include <optional>
#include <memory>

class QSGTexture;

namespace omaweb {

class BufferTileNode;
class WaylandSubsurface;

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
    // Desktop pages on the current site (the page options menu, remembered per
    // host): the site gets the desktop user agent.
    Q_PROPERTY(bool desktopPages READ desktopPages NOTIFY desktopPagesChanged)
    // WebGPU (experimental): only where WebKit gives pages a GPU adapter
    // (BrowserEngine::probeWebGPU). The page options menu has no row for it;
    // an empty "webgpu" file in the configuration directory turns it on.
    Q_PROPERTY(bool webGPUAvailable READ webGPUAvailable NOTIFY webGPUAvailableChanged)
    Q_PROPERTY(bool webGPU READ webGPU NOTIFY webGPUChanged)
    // The strip for missing video codecs: "" (none), "missing" (Install),
    // "installing" (Omarchy A's package install and its password window
    // are running), "installed" (Reload).
    Q_PROPERTY(QString codecState READ codecState NOTIFY codecStateChanged)
    // Whether the content filter is attached to the current page.
    Q_PROPERTY(bool filterActive READ filterActive NOTIFY filterActiveChanged)
    // How frames reach the screen: "gpu-dmabuf", "software-shm",
    // "mixed-shm-on-gpu", "mixed-dmabuf-on-software", or "none" before the
    // first frame. "mixed" means a copy per frame; renderProblem says why.
    Q_PROPERTY(bool aboveChrome READ aboveChrome WRITE setAboveChrome NOTIFY aboveChromeChanged)
    Q_PROPERTY(bool subsurfaceActive READ subsurfaceActive NOTIFY subsurfaceActiveChanged)
    // A page element (a video) is fullscreen: the window hides the bar.
    Q_PROPERTY(bool pageFullscreen READ pageFullscreen NOTIFY pageFullscreenChanged)
    Q_PROPERTY(QString renderPath READ renderPath NOTIFY renderPathChanged)
    Q_PROPERTY(QString renderProblem READ renderProblem NOTIFY renderPathChanged)
    // The page process was stopped to save memory; showing the page again
    // reloads it (restore()).
    Q_PROPERTY(bool trimmed READ trimmed NOTIFY trimmedChanged)
    // A blank page has finished loading (the warm start is ready).
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    // The address as the bar shows it: no scheme, no "www.".
    Q_PROPERTY(QString displayUrl READ displayUrl NOTIFY urlChanged)
    // displayUrl in pieces for the collapsing bar: the registrable domain
    // (public-suffix list) that the strip keeps, and what goes around it.
    // prefix + domain + suffix == displayUrl.
    Q_PROPERTY(QString addressPrefix READ addressPrefix NOTIFY urlChanged)
    Q_PROPERTY(QString addressDomain READ addressDomain NOTIFY urlChanged)
    Q_PROPERTY(QString addressSuffix READ addressSuffix NOTIFY urlChanged)

    // The page could not be shown. errorKind: "" (no error), "offline"
    // (no network), "unreachable" (the site did not answer) or
    // "certificate" (its certificate could not be verified; continueAnyway()
    // or leaveErrorPage()). errorHost is the site, errorDetail the engine's
    // code ("net::ERR_NAME_NOT_RESOLVED", "net::ERR_CERT_DATE_INVALID").
    Q_PROPERTY(QString errorKind READ errorKind NOTIFY errorChanged)
    Q_PROPERTY(QString errorHost READ errorHost NOTIFY errorChanged)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY errorChanged)

    // The newest download of this window. downloadState: "" (none),
    // "running", "finished" or "failed".
    Q_PROPERTY(QString downloadState READ downloadState NOTIFY downloadChanged)
    Q_PROPERTY(QString downloadName READ downloadName NOTIFY downloadChanged)
    Q_PROPERTY(QString downloadMimeType READ downloadMimeType NOTIFY downloadChanged)
    Q_PROPERTY(double downloadReceived READ downloadReceived NOTIFY downloadChanged)
    Q_PROPERTY(double downloadTotal READ downloadTotal NOTIFY downloadChanged)
    Q_PROPERTY(double downloadProgress READ downloadProgress NOTIFY downloadChanged)

public:
    explicit WebView(QQuickItem *parent = nullptr);
    ~WebView() override;

    QString url() const;
    QString title() const;
#ifdef OMAWEB_DEVELOPER_BUILD
    // Developer builds only (--info, --eval).
    QJsonObject infoSnapshot() const;
    using ScriptReply = std::function<void(bool, const QString &)>;
    void evaluateJavaScript(const QString &script, ScriptReply done);
#endif
    QString siteHost() const;
    bool loading() const;
    double progress() const;
    bool canGoBack() const;
    bool canGoForward() const;
    bool javascriptEnabled() const;
    bool desktopPages() const;
    bool webGPUAvailable() const;
    bool webGPU() const;
    QString codecState() const { return m_codecState; }
    bool filterActive() const { return m_filterAttached; }
    bool aboveChrome() const { return m_aboveChrome; }
    void setAboveChrome(bool);
    bool subsurfaceActive() const { return m_subsurfaceActive; }
    bool pageFullscreen() const { return m_pageFullscreen; }
    QString renderPath() const { return m_renderPath; }
    QString renderProblem() const { return m_renderProblem; }
    QString resumeUri() const { return m_trimmedUri.isEmpty() ? url() : m_trimmedUri; }
    bool trimmed() const { return m_trimmed; }
    bool ready() const { return m_ready; }
    QString displayUrl() const;
    QString addressPrefix() const;
    QString addressDomain() const;
    QString addressSuffix() const;
    QString errorKind() const { return m_errorKind; }
    QString errorHost() const { return m_errorHost; }
    QString errorDetail() const { return m_errorDetail; }
    QString downloadState() const { return m_downloadState; }
    QString downloadName() const;
    QString downloadMimeType() const { return m_downloadMime; }
    double downloadReceived() const { return m_downloadReceived; }
    double downloadTotal() const { return m_downloadTotal; }
    double downloadProgress() const;

    // What was typed into an address field: a URL, a host or a search.
    Q_INVOKABLE void openAddress(const QString &text);
    Q_INVOKABLE void load(const QString &uri);
    Q_INVOKABLE void goBack();
    Q_INVOKABLE void goForward();
    Q_INVOKABLE void reload();
    Q_INVOKABLE void stop();
    // The browser's own way out of a page's fullscreen (its exit button,
    // Escape): the window leaves fullscreen and WebKit follows.
    Q_INVOKABLE void exitFullscreen();
    Q_INVOKABLE void reloadOrStop();
    Q_INVOKABLE void toggleJavaScript();
    // Saves the choice for the current site and reloads this page with it.
    Q_INVOKABLE void setDesktopPages(bool desktop);
    Q_INVOKABLE bool setWebGPU(bool enabled);
    // The page options menu: removes cookies (logins), storage and cache of
    // the current site, or of every site, then reloads the page.
    Q_INVOKABLE void clearSiteData(bool allSites);
    // The codecs strip: installs the missing video packages through Omarchy
    // A's package install, which asks for the password in its own window.
    Q_INVOKABLE void installCodecs();
    // Codecs installed: a new page process (which finds the new GStreamer
    // plugins) loads this page again; the strip goes.
    Q_INVOKABLE void reloadWithCodecs();
    // Stop the page process (resident mode, memory pressure).
    Q_INVOKABLE void trimWebProcess();
    // Bring a trimmed page back (reloads the last address).
    Q_INVOKABLE void restore();
    // Suspend the content filter on this view (diagnostics).
    Q_INVOKABLE void setFilterSuspended(bool suspended);

    // Answers to the pop-ups the signals below ask for. Each request stays
    // open in WebKit until it is answered (or the page goes away).
    Q_INVOKABLE void chooseOption(int index);
    Q_INVOKABLE void closeOptionMenu();
    Q_INVOKABLE void answerScriptDialog(bool accepted, const QString &text = {});
    Q_INVOKABLE void authenticate(const QString &user, const QString &password);
    Q_INVOKABLE void cancelAuthentication();
    Q_INVOKABLE void chooseFiles(const QStringList &paths);
    // For the file picker's folder pages: whether a file is one the page
    // asked for, and its MIME type.
    Q_INVOKABLE bool accepts(const QStringList &accept, const QString &path) const;
    Q_INVOKABLE QString mimeTypeOf(const QString &path) const;
    Q_INVOKABLE void cancelFileChooser();
    Q_INVOKABLE void answerPermission(bool allow);
    // Certificate error page: open the site anyway (this certificate, this
    // host, until Omaweb quits), or go back where the page came from.
    Q_INVOKABLE void continueAnyway();
    Q_INVOKABLE void leaveErrorPage();

    // Long-press menus.
    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE void copyImage(const QString &uri);
    Q_INVOKABLE void saveUri(const QString &uri);

    // The download row.
    Q_INVOKABLE void cancelDownload();
    Q_INVOKABLE void retryDownload();
    Q_INVOKABLE void openDownload();
    Q_INVOKABLE void dismissDownload();

Q_SIGNALS:
    void urlChanged();
    void titleChanged();
    void loadingChanged();
    void progressChanged();
    void historyChanged();
    void javascriptChanged();
    void desktopPagesChanged();
    void webGPUChanged();
    void webGPUAvailableChanged();
    void filterActiveChanged();
    void renderPathChanged();
    void aboveChromeChanged();
    void subsurfaceActiveChanged();
    void pageFullscreenChanged();
    void trimmedChanged();
    void readyChanged();
    void loadFailed(const QString &uri, const QString &message);
    // The page process ended (trimmed or crashed); restore() reloads.
    void webProcessTerminated();
    void errorChanged();
    void downloadChanged();

    // Pop-ups the page asks for. items: [{label, enabled, selected, group}]
    // (group: a heading, not an option).
    void optionMenuRequested(const QVariantList &items);
    void optionMenuClosed();
    // kind: "alert", "confirm", "prompt" or "leave" (before unload).
    void scriptDialogRequested(const QString &kind, const QString &host, const QString &message, const QString &defaultText);
    void scriptDialogClosed();
    void authenticationRequested(const QString &host, const QString &realm, bool retry);
    void authenticationClosed();
    // recent: [{path, name, folder, mimeType}], newest first.
    void fileChooserRequested(const QStringList &accept, bool multiple, const QVariantList &recent);
    void fileChooserClosed();
    // kind: "location", "notifications", "camera", "microphone" or
    // "camera-microphone".
    void permissionRequested(const QString &kind, const QString &host);
    void codecStateChanged();
    void permissionClosed();
    void linkMenuRequested(const QString &uri);
    // A one-finger drag (or the wheel) went 16 pt further one way: +1 the
    // finger moved up (the page scrolls down), -1 down. From the input
    // forwarded to WebKit, not from the page, so it costs nothing.
    void dragged(int direction);
    void imageMenuRequested(const QString &uri, const QString &linkUri);

protected:
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override;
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
    bool setFullscreen(bool fullscreen) override;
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
    void reloadForNewSettings();
    void updateSurfaceMapping();
    void updateSurfaceGeometry();
    void updateFullscreenState();
    void followScreen();
    void setPageFullscreen(bool full);
    void watchFullscreenVideo();
    void setSubsurfaceActive(bool);
    void updateSize();
    void applyPageCache();
    void applyFilter(const QString &host);
    void applyJavaScriptFor(const QString &host);
    bool applyUserAgentFor(const QString &host);
    void frameShown();
    void releaseFrameBuffers();
    void watchForMedia();
    void stopWatchingForMedia();
    void setRenderPath(const QString &path, const QString &problem = {});
    void sendKey(QKeyEvent *event, bool press);

    // WebKit signal handlers.
    static gboolean onDecidePolicy(WebKitWebView *, WebKitPolicyDecision *, WebKitPolicyDecisionType, WebView *);
    static void onLoadChanged(WebKitWebView *, WebKitLoadEvent, WebView *);
    static gboolean onLoadFailed(WebKitWebView *, WebKitLoadEvent, const char *, GError *, WebView *);
    static WebKitWebView *onCreate(WebKitWebView *, WebKitNavigationAction *, WebView *);
    static void onWebProcessTerminated(WebKitWebView *, WebKitWebProcessTerminationReason, WebView *);
    static gboolean onLoadFailedWithTlsErrors(WebKitWebView *, const char *, GTlsCertificate *, GTlsCertificateFlags, WebView *);
    static gboolean onShowOptionMenu(WebKitWebView *, WebKitOptionMenu *, WebKitRectangle *, WebView *);
    static gboolean onScriptDialog(WebKitWebView *, WebKitScriptDialog *, WebView *);
    static gboolean onAuthenticate(WebKitWebView *, WebKitAuthenticationRequest *, WebView *);
    static gboolean onRunFileChooser(WebKitWebView *, WebKitFileChooserRequest *, WebView *);
    static gboolean onPermissionRequest(WebKitWebView *, WebKitPermissionRequest *, WebView *);
    static gboolean onQueryPermissionState(WebKitWebView *, WebKitPermissionStateQuery *, WebView *);
    static gboolean onShowNotification(WebKitWebView *, WebKitNotification *, WebView *);
    static gboolean onContextMenu(WebKitWebView *, WebKitContextMenu *, WebKitHitTestResult *, WebView *);
    static void onDownloadStarted(WebKitNetworkSession *, WebKitDownload *, WebView *);

    void setError(const QString &kind, const QString &host = {}, const QString &detail = {});
    void closePopups();
    void trackDownload(WebKitDownload *download);
    void releaseDownload();
    void longPress();
    void showInputPanelForTap();

    WebKitWebView *m_webView = nullptr;
    WebKitUserContentManager *m_contentManager = nullptr;
    QPointer<QQuickWindow> m_window;
    QString m_pendingUri;
    const AddressParts &addressParts() const;
    mutable QString m_addressUri;
    mutable AddressParts m_addressParts;
    int m_progressPercent = -1;
    bool m_ready = false;
    bool m_trimmed = false;
    QString m_trimmedUri;
    bool m_filterAttached = false;
    bool m_filterSuspended = false;
    QString m_filterHost;
    bool m_reloadWhenShown = false;
    WebKitUserScript *m_mediaWatch = nullptr;
    void setCodecState(const QString &state);
    QString m_codecState;
    std::unique_ptr<WaylandSubsurface> m_subsurface;
    bool m_subsurfaceActive = false;
    bool m_aboveChrome = false;
    bool m_pageFullscreen = false;
    QList<QMetaObject::Connection> m_screenConnections;
    bool m_escapeTaken = false;
    Qt::WindowStates m_beforeFullscreen = Qt::WindowNoState;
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
    // Render thread: the fence of the last frame, for the next released buffer.
    QAtomicInt m_releaseFence = -1;
    QString m_renderPath = QStringLiteral("none");
    QString m_renderProblem;
    bool m_warnedMixed = false;

    WPEBuffer *m_boundBuffer = nullptr; // the buffer the texture or image shows (not referenced)
    bool m_unseenFrames = false; // frames were taken as shown without being drawn (GUI thread, read in sync)
    const bool m_cacheTextures = OMAWEB_DEV_SWITCH("OMAWEB_CACHE_BUFFER_TEXTURES") != "0";
    const bool m_allowOpaque = OMAWEB_DEV_SWITCH("OMAWEB_OPAQUE_WEBVIEW") != "0";
    QString m_lastReportedPath;
    QString m_lastReportedProblem;
    bool m_discardFrameNode = false;

    // Input method.
    WPEInputMethodContext *m_imContext = nullptr;
    QRectF m_imCursor;
    QString m_imSurrounding;
    int m_imCursorPos = 0;
    int m_imAnchorPos = 0;

    std::optional<QPointF> m_lastPointer;
    QSet<int> m_touchIds; // touch points WebKit currently knows as down

    // Drag direction for the bar (dragged()).
    int m_dragId = -1;
    qreal m_dragLastY = 0;
    qreal m_dragTravel = 0;

    // A finger held still: the long-press menu.
    QTimer m_longPressTimer;
    int m_longPressId = -1;
    QPointF m_longPressStart;

    // Error page.
    QString m_errorKind;
    QString m_errorHost;
    QString m_errorDetail;
    QString m_failedUri; // the address the error page is about
    GTlsCertificate *m_certificate = nullptr;
    QString m_certificateUri;

    // Open pop-up requests (at most one of each).
    WebKitOptionMenu *m_optionMenu = nullptr;
    WebKitScriptDialog *m_scriptDialog = nullptr;
    WebKitAuthenticationRequest *m_authentication = nullptr;
    WebKitFileChooserRequest *m_fileChooser = nullptr;
    WebKitPermissionRequest *m_permission = nullptr;
    QString m_permissionKind;
    QString m_permissionHost;

    // The download row.
    WebKitDownload *m_download = nullptr;
    QString m_downloadState;
    QString m_downloadUri;
    QString m_downloadPath;
    QString m_downloadSuggested;
    QString m_downloadMime;
    double m_downloadReceived = 0;
    double m_downloadTotal = 0;
    bool m_downloadFailed = false;
};

} // namespace omaweb
