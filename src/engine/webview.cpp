#include "webview.h"

#include "../core/address.h"
#include "browserengine.h"

#include <EGL/egl.h>

#include <QCursor>
#include <QGuiApplication>
#include <QInputMethod>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGRenderNode>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QTouchEvent>
#include <QtMath>

#include <utility>

namespace omaweb {

namespace {

constexpr quint32 fourcc(char a, char b, char c, char d)
{
    return quint32(uchar(a)) | (quint32(uchar(b)) << 8) | (quint32(uchar(c)) << 16) | (quint32(uchar(d)) << 24);
}
constexpr quint32 formatXRGB8888 = fourcc('X', 'R', '2', '4');
constexpr quint32 formatXBGR8888 = fourcc('X', 'B', '2', '4');

// Height of one software tile, in logical pixels: damage is honoured at this
// granularity (Qt's software renderer repaints whole nodes).
constexpr int tileHeight = 128;

// glEGLImageTargetTexture2DOES binds an EGLImage to a texture without a
// copy (GL_OES_EGL_image).
using ImageTargetTexture2DOES = void (*)(unsigned target, void *image);
ImageTargetTexture2DOES imageTargetTexture2DOES()
{
    static auto proc = reinterpret_cast<ImageTargetTexture2DOES>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    return proc;
}

WPEModifiers keyboardModifiers(Qt::KeyboardModifiers modifiers)
{
    unsigned result = 0;
    if (modifiers & Qt::ShiftModifier)
        result |= WPE_MODIFIER_KEYBOARD_SHIFT;
    if (modifiers & Qt::ControlModifier)
        result |= WPE_MODIFIER_KEYBOARD_CONTROL;
    if (modifiers & Qt::AltModifier)
        result |= WPE_MODIFIER_KEYBOARD_ALT;
    if (modifiers & Qt::MetaModifier)
        result |= WPE_MODIFIER_KEYBOARD_META;
    return static_cast<WPEModifiers>(result);
}

WPEModifiers pointerModifiers(Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers)
{
    unsigned result = keyboardModifiers(modifiers);
    if (buttons & Qt::LeftButton)
        result |= WPE_MODIFIER_POINTER_BUTTON1;
    if (buttons & Qt::MiddleButton)
        result |= WPE_MODIFIER_POINTER_BUTTON2;
    if (buttons & Qt::RightButton)
        result |= WPE_MODIFIER_POINTER_BUTTON3;
    return static_cast<WPEModifiers>(result);
}

guint wpeButton(Qt::MouseButton button)
{
    switch (button) {
    case Qt::LeftButton: return WPE_BUTTON_PRIMARY;
    case Qt::MiddleButton: return WPE_BUTTON_MIDDLE;
    case Qt::RightButton: return WPE_BUTTON_SECONDARY;
    default: return 0;
    }
}

// The X keysym of a key event. On Wayland (and X11) Qt's native virtual key
// is the xkb keysym already; this covers events without one (synthesized,
// offscreen).
guint keyvalFor(const QKeyEvent *event)
{
    if (event->nativeVirtualKey())
        return event->nativeVirtualKey();
    switch (event->key()) {
    case Qt::Key_Backspace: return WPE_KEY_BackSpace;
    case Qt::Key_Return: return WPE_KEY_Return;
    case Qt::Key_Enter: return WPE_KEY_KP_Enter;
    case Qt::Key_Tab: return WPE_KEY_Tab;
    case Qt::Key_Backtab: return WPE_KEY_ISO_Left_Tab;
    case Qt::Key_Escape: return WPE_KEY_Escape;
    case Qt::Key_Left: return WPE_KEY_Left;
    case Qt::Key_Right: return WPE_KEY_Right;
    case Qt::Key_Up: return WPE_KEY_Up;
    case Qt::Key_Down: return WPE_KEY_Down;
    case Qt::Key_Home: return WPE_KEY_Home;
    case Qt::Key_End: return WPE_KEY_End;
    case Qt::Key_PageUp: return WPE_KEY_Page_Up;
    case Qt::Key_PageDown: return WPE_KEY_Page_Down;
    case Qt::Key_Delete: return WPE_KEY_Delete;
    case Qt::Key_Insert: return WPE_KEY_Insert;
    default: break;
    }
    const QList<uint> text = event->text().toUcs4();
    return text.isEmpty() ? 0 : wpe_unicode_to_keyval(text.first());
}

Qt::CursorShape cursorShape(const char *name)
{
    static const struct { const char *name; Qt::CursorShape shape; } shapes[] = {
        {"default", Qt::ArrowCursor}, {"pointer", Qt::PointingHandCursor}, {"text", Qt::IBeamCursor},
        {"vertical-text", Qt::IBeamCursor}, {"wait", Qt::WaitCursor}, {"progress", Qt::BusyCursor},
        {"crosshair", Qt::CrossCursor}, {"move", Qt::SizeAllCursor}, {"grab", Qt::OpenHandCursor},
        {"grabbing", Qt::ClosedHandCursor}, {"not-allowed", Qt::ForbiddenCursor}, {"no-drop", Qt::ForbiddenCursor},
        {"help", Qt::WhatsThisCursor}, {"none", Qt::BlankCursor}, {"ew-resize", Qt::SizeHorCursor},
        {"e-resize", Qt::SizeHorCursor}, {"w-resize", Qt::SizeHorCursor}, {"col-resize", Qt::SplitHCursor},
        {"ns-resize", Qt::SizeVerCursor}, {"n-resize", Qt::SizeVerCursor}, {"s-resize", Qt::SizeVerCursor},
        {"row-resize", Qt::SplitVCursor}, {"nesw-resize", Qt::SizeBDiagCursor}, {"ne-resize", Qt::SizeBDiagCursor},
        {"sw-resize", Qt::SizeBDiagCursor}, {"nwse-resize", Qt::SizeFDiagCursor}, {"nw-resize", Qt::SizeFDiagCursor},
        {"se-resize", Qt::SizeFDiagCursor},
    };
    for (const auto &entry : shapes) {
        if (name && qstrcmp(name, entry.name) == 0)
            return entry.shape;
    }
    return Qt::ArrowCursor;
}

Qt::InputMethodHints inputHints(WPEInputMethodContext *context)
{
    Qt::InputMethodHints hints = Qt::ImhNone;
    if (!context)
        return hints;
    switch (wpe_input_method_context_get_input_purpose(context)) {
    case WPE_INPUT_PURPOSE_DIGITS: hints |= Qt::ImhDigitsOnly; break;
    case WPE_INPUT_PURPOSE_NUMBER: hints |= Qt::ImhFormattedNumbersOnly; break;
    case WPE_INPUT_PURPOSE_PHONE: hints |= Qt::ImhDialableCharactersOnly; break;
    case WPE_INPUT_PURPOSE_URL: hints |= Qt::ImhUrlCharactersOnly | Qt::ImhNoAutoUppercase; break;
    case WPE_INPUT_PURPOSE_EMAIL: hints |= Qt::ImhEmailCharactersOnly | Qt::ImhNoAutoUppercase; break;
    case WPE_INPUT_PURPOSE_PIN: hints |= Qt::ImhDigitsOnly; Q_FALLTHROUGH();
    case WPE_INPUT_PURPOSE_PASSWORD:
        hints |= Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase;
        break;
    default: break;
    }
    const WPEInputHints wpeHints = wpe_input_method_context_get_input_hints(context);
    if (wpeHints & WPE_INPUT_HINT_LOWERCASE)
        hints |= Qt::ImhPreferLowercase;
    if (wpeHints & WPE_INPUT_HINT_UPPERCASE_CHARS)
        hints |= Qt::ImhPreferUppercase;
    if (wpeHints & WPE_INPUT_HINT_NO_SPELLCHECK)
        hints |= Qt::ImhNoPredictiveText;
    if (wpeHints & WPE_INPUT_HINT_PRIVATE)
        hints |= Qt::ImhSensitiveData;
    return hints;
}

// Deletes render-thread GL objects on the render thread.
class TextureCleanup : public QRunnable
{
public:
    TextureCleanup(QSGTexture *texture, unsigned textureId)
        : m_texture(texture), m_textureId(textureId) { }
    void run() override
    {
        delete m_texture;
        if (m_textureId) {
            if (auto *context = QOpenGLContext::currentContext())
                context->functions()->glDeleteTextures(1, &m_textureId);
        }
    }

private:
    QSGTexture *m_texture;
    GLuint m_textureId;
};

} // namespace

// One horizontal band of a shared-memory frame, painted with QPainter by
// Qt's software renderer straight from WebKit's shared memory.
class BufferTileNode : public QSGRenderNode
{
public:
    void set(QQuickWindow *window, const QImage *image, const QRectF &target, const QRectF &source)
    {
        m_window = window;
        m_image = image;
        m_target = target;
        m_source = source;
    }
    const QRectF &target() const { return m_target; }

    void render(const RenderState *state) override
    {
        if (!m_window || !m_image || m_image->isNull())
            return;
        auto *painter = static_cast<QPainter *>(
            m_window->rendererInterface()->getResource(m_window, QSGRendererInterface::PainterResource));
        if (!painter)
            return;
        painter->save();
        painter->setTransform(matrix()->toTransform());
        painter->setOpacity(inheritedOpacity());
        if (const QRegion *clip = state->clipRegion(); clip && !clip->isEmpty())
            painter->setClipRegion(*clip, Qt::ReplaceClip);
        painter->drawImage(m_target, *m_image, m_source);
        painter->restore();
    }
    StateFlags changedStates() const override { return {}; }
    RenderingFlags flags() const override { return BoundedRectRendering; }
    QRectF rect() const override { return m_target; }

private:
    QQuickWindow *m_window = nullptr;
    const QImage *m_image = nullptr;
    QRectF m_target;
    QRectF m_source;
};

WebView::WebView(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
    setFlag(ItemIsFocusScope, true);
    setActiveFocusOnTab(true);
    setAcceptedMouseButtons(Qt::AllButtons);
    setAcceptHoverEvents(true);
    setAcceptTouchEvents(true);
}

WebView::~WebView()
{
    destroyWebView();
    if (m_window && (m_texture || m_textureId))
        m_window->scheduleRenderJob(new TextureCleanup(m_texture, m_textureId), QQuickWindow::NoStage);
}

// --- properties -------------------------------------------------------------

QString WebView::url() const
{
    if (!m_webView)
        return m_pendingUri;
    return QString::fromUtf8(webkit_web_view_get_uri(m_webView));
}

QString WebView::title() const
{
    return m_webView ? QString::fromUtf8(webkit_web_view_get_title(m_webView)) : QString();
}

QString WebView::siteHost() const
{
    return omaweb::siteHost(url());
}

bool WebView::loading() const
{
    return m_webView && webkit_web_view_is_loading(m_webView);
}

double WebView::progress() const
{
    return m_webView ? webkit_web_view_get_estimated_load_progress(m_webView) : 0.0;
}

bool WebView::canGoBack() const
{
    return m_webView && webkit_web_view_can_go_back(m_webView);
}

bool WebView::canGoForward() const
{
    return m_webView && webkit_web_view_can_go_forward(m_webView);
}

bool WebView::javascriptEnabled() const
{
    auto *engine = BrowserEngine::instance();
    return !engine || engine->javascript().isEnabled(siteHost());
}

// --- actions ----------------------------------------------------------------

void WebView::openAddress(const QString &text)
{
    const QString uri = addressToUri(text);
    if (!uri.isEmpty())
        load(uri);
}

void WebView::load(const QString &uri)
{
    if (!m_webView) {
        m_pendingUri = uri;
        Q_EMIT urlChanged();
        return;
    }
    if (m_trimmed) {
        m_trimmed = false;
        m_trimmedUri.clear();
        Q_EMIT trimmedChanged();
    }
    forceActiveFocus();
    webkit_web_view_load_uri(m_webView, uri.toUtf8().constData());
}

void WebView::goBack()
{
    if (m_webView)
        webkit_web_view_go_back(m_webView);
}

void WebView::goForward()
{
    if (m_webView)
        webkit_web_view_go_forward(m_webView);
}

void WebView::reload()
{
    if (m_webView)
        webkit_web_view_reload(m_webView);
}

void WebView::stop()
{
    if (m_webView)
        webkit_web_view_stop_loading(m_webView);
}

void WebView::reloadOrStop()
{
    loading() ? stop() : reload();
}

void WebView::toggleJavaScript()
{
    auto *engine = BrowserEngine::instance();
    const QString host = siteHost();
    if (!engine || !m_webView || host.isEmpty())
        return;
    const bool enable = !engine->javascript().isEnabled(host);
    QString error;
    if (!engine->javascript().setEnabled(host, enable, &error)) {
        qWarning("omaweb: saving JavaScript preferences: %s", qPrintable(error));
        return;
    }
    applyPageCache();
    webkit_settings_set_enable_javascript(settings(), enable);
    Q_EMIT javascriptChanged();
    webkit_web_view_reload(m_webView);
}

void WebView::trimWebProcess()
{
    if (!m_webView || m_trimmed)
        return;
    m_trimmedUri = url();
    webkit_web_view_stop_loading(m_webView);
    webkit_web_view_terminate_web_process(m_webView);
    m_trimmed = true;
    Q_EMIT trimmedChanged();
}

void WebView::restore()
{
    if (!m_trimmed)
        return;
    QString target = m_trimmedUri.isEmpty() ? url() : m_trimmedUri;
    if (target.isEmpty())
        target = QStringLiteral("about:blank");
    load(target);
}

void WebView::setFilterSuspended(bool suspended)
{
    m_filterSuspended = suspended;
    applyFilter(m_filterHost);
}

// --- lifecycle --------------------------------------------------------------

void WebView::componentComplete()
{
    QQuickItem::componentComplete();
    attachToWindow(window());
}

void WebView::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickItem::itemChange(change, value);
    switch (change) {
    case ItemSceneChange:
        attachToWindow(value.window);
        break;
    case ItemVisibleHasChanged:
        updateMapped();
        break;
    case ItemActiveFocusHasChanged:
        if (auto *view = wpeView())
            value.boolValue ? wpe_view_focus_in(view) : wpe_view_focus_out(view);
        break;
    case ItemDevicePixelRatioHasChanged:
        if (auto *view = wpeView(); view && m_window)
            setViewScale(view, m_window->effectiveDevicePixelRatio());
        break;
    default:
        break;
    }
}

void WebView::attachToWindow(QQuickWindow *window)
{
    if (!window || window == m_window || !isComponentComplete())
        return;
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    connect(window, &QQuickWindow::frameSwapped, this, [this] {
        if (m_ackQueued.fetchAndStoreOrdered(0))
            frameShown();
    }, Qt::QueuedConnection);
    connect(window, &QWindow::visibleChanged, this, &WebView::updateMapped);
    connect(window, &QWindow::activeChanged, this, [this] {
        if (auto *view = wpeView())
            setViewActive(view, m_window && m_window->isActive());
    });
    if (m_webView)
        return;
    // The display needs Qt's renderer (OpenGL context or software), which
    // exists once the scene graph is initialized.
    if (window->isSceneGraphInitialized())
        createWebView();
    else
        connect(window, &QQuickWindow::sceneGraphInitialized, this, &WebView::createWebView, Qt::QueuedConnection);
}

WPEView *WebView::wpeView() const
{
    return m_webView ? webkit_web_view_get_wpe_view(m_webView) : nullptr;
}

WebKitSettings *WebView::settings() const
{
    return m_webView ? webkit_web_view_get_settings(m_webView) : nullptr;
}

void WebView::createWebView()
{
    if (m_webView || !m_window)
        return;
    auto *engine = BrowserEngine::instance();
    QString error;
    if (!engine || !engine->ensureDisplay(m_window, &error)) {
        qWarning("omaweb: cannot show web pages: %s", qPrintable(error));
        setRenderPath(QStringLiteral("none"), error);
        return;
    }

    WebKitSettings *settings = webkit_settings_new();
    webkit_settings_set_user_agent(settings, BrowserEngine::mobileUserAgent());
    webkit_settings_set_enable_smooth_scrolling(settings, FALSE);
    // Media plays only after a tap (Berkay Kösebay, omarchy-a#193).
    webkit_settings_set_media_playback_requires_user_gesture(settings, TRUE);
    webkit_settings_set_enable_media(settings, TRUE);
    webkit_settings_set_media_playback_allows_inline(settings, TRUE);
    m_pageCacheDefault = !BrowserEngine::lowMemoryDevice();

    m_contentManager = webkit_user_content_manager_new();
    WebKitWebsitePolicies *policies = webkit_website_policies_new_with_policies("autoplay", WEBKIT_AUTOPLAY_DENY, nullptr);

    m_webView = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW,
        "display", engine->display(),
        "web-context", engine->webContext(),
        "network-session", engine->networkSession(),
        "settings", settings,
        "user-content-manager", m_contentManager,
        "website-policies", policies,
        nullptr));
    g_object_unref(settings);
    g_object_unref(policies);

    WPEView *view = wpeView();
    setViewSink(view, this);
    setViewScale(view, m_window->effectiveDevicePixelRatio());
    updateSize();
    setViewActive(view, m_window->isActive());
    if (hasActiveFocus())
        wpe_view_focus_in(view);
    connectSignals();
    connect(engine, &BrowserEngine::filterChanged, this, [this] { applyFilter(m_filterHost); });
    applyPageCache();
    updateMapped();

    if (engine->mode() == RenderMode::OpenGL && !displayHasDrmDevice(engine->display()))
        setRenderPath(QStringLiteral("none"), displayDrmProblem(engine->display()));

    const QString pending = m_pendingUri;
    m_pendingUri.clear();
    if (!pending.isEmpty())
        load(pending);
    Q_EMIT urlChanged();
    Q_EMIT historyChanged();
}

void WebView::destroyWebView()
{
    if (!m_webView)
        return;
    g_signal_handlers_disconnect_by_data(m_webView, this);
    g_signal_handlers_disconnect_by_data(webkit_web_view_get_back_forward_list(m_webView), this);
    WPEView *view = wpeView();
    setViewSink(view, nullptr);
    for (WPEBuffer **buffer : {&m_pending, &m_inFlight, &m_committed}) {
        if (*buffer) {
            g_object_unref(*buffer);
            *buffer = nullptr;
        }
    }
    g_clear_object(&m_webView);
    g_clear_object(&m_contentManager);
}

void WebView::connectSignals()
{
    g_signal_connect(m_webView, "decide-policy", G_CALLBACK(onDecidePolicy), this);
    g_signal_connect(m_webView, "load-changed", G_CALLBACK(onLoadChanged), this);
    g_signal_connect(m_webView, "load-failed", G_CALLBACK(onLoadFailed), this);
    g_signal_connect(m_webView, "create", G_CALLBACK(onCreate), this);
    g_signal_connect(m_webView, "web-process-terminated", G_CALLBACK(onWebProcessTerminated), this);
    g_signal_connect_swapped(m_webView, "notify::uri", G_CALLBACK(+[](WebView *self) {
        Q_EMIT self->urlChanged();
        Q_EMIT self->javascriptChanged();
    }), this);
    g_signal_connect_swapped(m_webView, "notify::title", G_CALLBACK(+[](WebView *self) { Q_EMIT self->titleChanged(); }), this);
    g_signal_connect_swapped(m_webView, "notify::is-loading", G_CALLBACK(+[](WebView *self) { Q_EMIT self->loadingChanged(); }), this);
    g_signal_connect_swapped(m_webView, "notify::estimated-load-progress", G_CALLBACK(+[](WebView *self) { Q_EMIT self->progressChanged(); }), this);
    g_signal_connect_swapped(webkit_web_view_get_back_forward_list(m_webView), "changed",
        G_CALLBACK(+[](WebView *self) { Q_EMIT self->historyChanged(); }), this);
}

// --- page policy (Berkay Kösebay's, omarchy-a#193) ---------------------------

gboolean WebView::onDecidePolicy(WebKitWebView *, WebKitPolicyDecision *decision, WebKitPolicyDecisionType type, WebView *self)
{
    if (type != WEBKIT_POLICY_DECISION_TYPE_RESPONSE)
        return FALSE;
    auto *response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
    if (!webkit_response_policy_decision_is_main_frame_main_resource(response)
        || !webkit_response_policy_decision_is_mime_type_supported(response))
        return FALSE;
    // Also after redirects: the destination's settings apply before the
    // document parses its subresources.
    const QString host = omaweb::siteHost(QString::fromUtf8(
        webkit_uri_response_get_uri(webkit_response_policy_decision_get_response(response))));
    self->applyJavaScriptFor(host);
    self->applyFilter(host);
    return FALSE;
}

void WebView::onLoadChanged(WebKitWebView *, WebKitLoadEvent event, WebView *self)
{
    if (event == WEBKIT_LOAD_COMMITTED) {
        // A back/forward-cache restore commits without a network response.
        self->applyFilter(self->siteHost());
        Q_EMIT self->javascriptChanged();
    } else if (event == WEBKIT_LOAD_FINISHED && !self->m_ready) {
        self->m_ready = true;
        Q_EMIT self->readyChanged();
    }
}

gboolean WebView::onLoadFailed(WebKitWebView *, WebKitLoadEvent, const char *uri, GError *error, WebView *self)
{
    Q_EMIT self->loadFailed(QString::fromUtf8(uri), QString::fromUtf8(error ? error->message : ""));
    return FALSE;
}

WebKitWebView *WebView::onCreate(WebKitWebView *webView, WebKitNavigationAction *action, WebView *)
{
    // One page per window: links that want a new window open here. Only web
    // links are replayed.
    WebKitURIRequest *request = webkit_navigation_action_get_request(action);
    const QString uri = QString::fromUtf8(webkit_uri_request_get_uri(request));
    if (uri.startsWith(QLatin1String("https://"), Qt::CaseInsensitive) || uri.startsWith(QLatin1String("http://"), Qt::CaseInsensitive))
        webkit_web_view_load_request(webView, request);
    return nullptr;
}

void WebView::onWebProcessTerminated(WebKitWebView *, WebKitWebProcessTerminationReason, WebView *self)
{
    self->m_ready = false;
    if (!self->m_trimmed) {
        self->m_trimmed = true;
        self->m_trimmedUri = self->url();
        Q_EMIT self->trimmedChanged();
    }
    Q_EMIT self->readyChanged();
    Q_EMIT self->webProcessTerminated();
}

void WebView::applyPageCache()
{
    // A back/forward-cache restore skips the response policy, so a page
    // could come back with the wrong JavaScript setting: no page cache while
    // any site has JavaScript off, nor on 1 GiB devices.
    auto *engine = BrowserEngine::instance();
    if (auto *s = settings())
        webkit_settings_set_enable_page_cache(s, m_pageCacheDefault && engine && !engine->javascript().anyDisabled());
}

void WebView::applyJavaScriptFor(const QString &host)
{
    auto *engine = BrowserEngine::instance();
    if (auto *s = settings())
        webkit_settings_set_enable_javascript(s, !engine || engine->javascript().isEnabled(host));
}

void WebView::applyFilter(const QString &host)
{
    m_filterHost = host;
    auto *engine = BrowserEngine::instance();
    WebKitUserContentFilter *filter = engine ? engine->compiledFilter() : nullptr;
    if (!m_contentManager || !filter)
        return;
    const bool want = !m_filterSuspended && engine->filter()->appliesTo(host);
    if (want == m_filterAttached)
        return;
    if (want)
        webkit_user_content_manager_add_filter(m_contentManager, filter);
    else
        webkit_user_content_manager_remove_filter(m_contentManager, filter);
    m_filterAttached = want;
    Q_EMIT filterActiveChanged();
}

// --- geometry and visibility -------------------------------------------------

void WebView::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size())
        updateSize();
}

void WebView::updateSize()
{
    if (auto *view = wpeView())
        resizeView(view, qMax(1, qFloor(width())), qMax(1, qFloor(height())));
}

void WebView::updateMapped()
{
    WPEView *view = wpeView();
    const bool want = view && isVisible() && m_window && m_window->isVisible();
    if (want == m_mapped)
        return;
    m_mapped = want;
    if (!view)
        return;
    if (want) {
        wpe_view_set_visible(view, TRUE);
        wpe_view_map(view);
        update();
    } else {
        wpe_view_unmap(view);
        // Nothing renders while hidden: hand back a frame that was synced
        // but will not be swapped, so WebKit does not wait for it.
        if (m_ackQueued.fetchAndStoreOrdered(0) || m_inFlight)
            frameShown();
    }
}

// --- frames -----------------------------------------------------------------

bool WebView::renderBuffer(WPEBuffer *buffer, const WPERectangle *damage, guint nDamage)
{
    if (!m_window)
        return false;
    WPEView *view = wpeView();
    // WebKit sends the next frame only after buffer-rendered, so at most
    // one frame waits; should a newer one come anyway, the older is dropped.
    if (m_pending) {
        wpe_view_buffer_released(view, m_pending);
        g_object_unref(m_pending);
    }
    m_pending = WPE_BUFFER(g_object_ref(buffer));

    const int bufferWidth = wpe_buffer_get_width(buffer);
    const double scale = width() > 0 ? bufferWidth / width() : 1.0;
    m_pendingDamage = QRegion();
    for (guint i = 0; i < nDamage; ++i) {
        const QRectF rect(damage[i].x / scale, damage[i].y / scale, damage[i].width / scale, damage[i].height / scale);
        m_pendingDamage += rect.toAlignedRect();
    }

    if (!m_mapped) {
        // Not on screen: take it as shown right away.
        m_inFlight = m_pending;
        m_pending = nullptr;
        frameShown();
        update();
        return true;
    }
    update();
    return true;
}

void WebView::frameShown()
{
    if (!m_inFlight)
        return;
    WPEView *view = wpeView();
    if (m_committed && m_committed != m_inFlight) {
        if (view)
            wpe_view_buffer_released(view, m_committed);
        g_object_unref(m_committed);
    } else if (m_committed) {
        g_object_unref(m_committed);
    }
    m_committed = m_inFlight;
    m_inFlight = nullptr;
    if (view)
        wpe_view_buffer_rendered(view, m_committed);
}

void WebView::setRenderPath(const QString &path, const QString &problem)
{
    if (path == m_renderPath && problem == m_renderProblem)
        return;
    m_renderPath = path;
    m_renderProblem = problem;
    if (path.startsWith(QLatin1String("mixed")) && !m_warnedMixed) {
        m_warnedMixed = true;
        qWarning("omaweb: frames are copied (%s): %s", qPrintable(path), qPrintable(problem));
    }
    Q_EMIT renderPathChanged();
}

QSGNode *WebView::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    auto *engine = BrowserEngine::instance();
    if (!m_webView || !engine || !engine->display() || !m_window) {
        delete oldNode;
        return nullptr;
    }

    // Runs on the render thread while the GUI thread waits.
    WPEBuffer *fresh = m_pending;
    const QRegion damage = m_pendingDamage;
    if (fresh) {
        m_pending = nullptr;
        m_pendingDamage = QRegion();
        m_inFlight = fresh;
    }
    WPEBuffer *shown = fresh ? fresh : m_committed;
    if (!shown) {
        delete oldNode;
        return nullptr;
    }

    QString path;
    QString problem;
    QSGNode *result = nullptr;
    const QSize bufferSize(wpe_buffer_get_width(shown), wpe_buffer_get_height(shown));

    if (engine->mode() == RenderMode::OpenGL) {
        auto *node = static_cast<QSGSimpleTextureNode *>(oldNode);
        if (!node) {
            node = new QSGSimpleTextureNode;
            node->setOwnsTexture(false);
            node->setFiltering(QSGTexture::Linear);
        }
        if (fresh && WPE_IS_BUFFER_DMA_BUF(fresh)) {
            // Zero copy: the DMA-BUF becomes an EGLImage (cached on the
            // buffer by WPE) bound to our texture.
            GError *error = nullptr;
            void *image = wpe_buffer_import_to_egl_image(fresh, &error);
            QOpenGLContext *context = QOpenGLContext::currentContext();
            if (image && context && imageTargetTexture2DOES()) {
                QOpenGLFunctions *gl = context->functions();
                const bool newTexture = !m_textureId;
                if (newTexture) {
                    gl->glGenTextures(1, &m_textureId);
                    gl->glBindTexture(GL_TEXTURE_2D, m_textureId);
                    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                }
                gl->glBindTexture(GL_TEXTURE_2D, m_textureId);
                imageTargetTexture2DOES()(GL_TEXTURE_2D, image);
                gl->glBindTexture(GL_TEXTURE_2D, 0);
                const quint32 format = wpe_buffer_dma_buf_get_format(WPE_BUFFER_DMA_BUF(fresh));
                const bool opaque = format == formatXRGB8888 || format == formatXBGR8888;
                if (!m_texture || !m_textureNative || m_textureSize != bufferSize || m_textureOpaque != opaque) {
                    delete m_texture;
                    m_texture = QNativeInterface::QSGOpenGLTexture::fromNative(m_textureId, m_window, bufferSize,
                        opaque ? QQuickWindow::CreateTextureOptions() : QQuickWindow::TextureHasAlphaChannel);
                    m_textureSize = bufferSize;
                    m_textureNative = true;
                    m_textureOpaque = opaque;
                }
                path = QStringLiteral("gpu-dmabuf");
            } else {
                problem = QString::fromUtf8(error ? error->message : "cannot bind EGL images (GL_OES_EGL_image)");
                path = QStringLiteral("none");
            }
            g_clear_error(&error);
        } else if (fresh && WPE_IS_BUFFER_SHM(fresh)) {
            // Mixed: WebKit drew into shared memory, Qt draws with the GPU.
            // The pixels must be uploaded into a texture every frame.
            GBytes *bytes = wpe_buffer_shm_get_data(WPE_BUFFER_SHM(fresh));
            gsize size = 0;
            const auto *data = static_cast<const uchar *>(g_bytes_get_data(bytes, &size));
            const QImage image(data, bufferSize.width(), bufferSize.height(), int(wpe_buffer_shm_get_stride(WPE_BUFFER_SHM(fresh))),
                               QImage::Format_ARGB32_Premultiplied);
            delete m_texture;
            m_texture = m_window->createTextureFromImage(image);
            m_textureSize = bufferSize;
            m_textureNative = false;
            path = QStringLiteral("mixed-shm-on-gpu");
            problem = displayDrmProblem(engine->display());
            if (problem.isEmpty())
                problem = QStringLiteral("WebKit sent shared memory although a DRM device was given");
        }
        if (m_texture) {
            node->setTexture(m_texture);
            node->setRect(boundingRect());
            node->markDirty(QSGNode::DirtyMaterial);
        }
        result = node;
    } else {
        if (fresh && WPE_IS_BUFFER_SHM(fresh)) {
            // Zero copy: QImage points into WebKit's shared memory.
            GBytes *bytes = wpe_buffer_shm_get_data(WPE_BUFFER_SHM(fresh));
            gsize size = 0;
            const auto *data = static_cast<const uchar *>(g_bytes_get_data(bytes, &size));
            m_frameImage = QImage(data, bufferSize.width(), bufferSize.height(), int(wpe_buffer_shm_get_stride(WPE_BUFFER_SHM(fresh))),
                                  QImage::Format_ARGB32_Premultiplied);
            path = QStringLiteral("software-shm");
        } else if (fresh) {
            // Mixed: a GPU buffer read back for the software renderer.
            GError *error = nullptr;
            GBytes *pixels = wpe_buffer_import_to_pixels(fresh, &error);
            if (pixels) {
                gsize size = 0;
                const auto *data = static_cast<const uchar *>(g_bytes_get_data(pixels, &size));
                m_frameImage = QImage(data, bufferSize.width(), bufferSize.height(), bufferSize.width() * 4,
                                      QImage::Format_ARGB32_Premultiplied);
                path = QStringLiteral("mixed-dmabuf-on-software");
                problem = QStringLiteral("WebKit sent a GPU buffer to the software renderer");
            } else {
                path = QStringLiteral("none");
                problem = QString::fromUtf8(error ? error->message : "cannot read the frame");
            }
            g_clear_error(&error);
        }

        QSGNode *root = oldNode ? oldNode : new QSGNode;
        const QRectF bounds = boundingRect();
        const int tiles = qMax(1, qCeil(bounds.height() / tileHeight));
        while (root->childCount() < tiles)
            root->appendChildNode(new BufferTileNode);
        while (root->childCount() > tiles) {
            QSGNode *last = root->lastChild();
            root->removeChildNode(last);
            delete last;
        }
        const double sx = bounds.width() > 0 ? m_frameImage.width() / bounds.width() : 1.0;
        const double sy = bounds.height() > 0 ? m_frameImage.height() / bounds.height() : 1.0;
        int index = 0;
        for (QSGNode *child = root->firstChild(); child; child = child->nextSibling(), ++index) {
            auto *tile = static_cast<BufferTileNode *>(child);
            const double top = index * tileHeight;
            const QRectF target(0, top, bounds.width(), qMin<double>(tileHeight, bounds.height() - top));
            const QRectF source(0, top * sy, target.width() * sx, target.height() * sy);
            const bool moved = tile->target() != target;
            tile->set(m_window, &m_frameImage, target, source);
            if (moved || (fresh && (damage.isEmpty() || damage.intersects(target.toAlignedRect()))))
                tile->markDirty(QSGNode::DirtyMaterial);
        }
        result = root;
    }

    if (fresh)
        m_ackQueued.storeRelease(1);
    if (!path.isEmpty()) {
        QMetaObject::invokeMethod(this, [this, path, problem] { setRenderPath(path, problem); }, Qt::QueuedConnection);
    }
    return result;
}

void WebView::releaseResources()
{
    if (m_window && (m_texture || m_textureId))
        m_window->scheduleRenderJob(new TextureCleanup(m_texture, m_textureId), QQuickWindow::NoStage);
    m_texture = nullptr;
    m_textureId = 0;
}

// --- input ------------------------------------------------------------------

void WebView::mousePressEvent(QMouseEvent *event)
{
    WPEView *view = wpeView();
    if (!view) {
        event->ignore();
        return;
    }
    forceActiveFocus(Qt::MouseFocusReason);
    const QPointF p = event->position();
    const guint button = wpeButton(event->button());
    const guint count = wpe_view_compute_press_count(view, p.x(), p.y(), button, event->timestamp());
    WPEEvent *wpeEvent = wpe_event_pointer_button_new(WPE_EVENT_POINTER_DOWN, view, WPE_INPUT_SOURCE_MOUSE, event->timestamp(),
        pointerModifiers(event->buttons(), event->modifiers()), button, p.x(), p.y(), count);
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
    event->accept();
}

void WebView::mouseMoveEvent(QMouseEvent *event)
{
    WPEView *view = wpeView();
    if (!view)
        return;
    const QPointF p = event->position();
    const QPointF delta = m_lastPointer ? p - *m_lastPointer : QPointF();
    m_lastPointer = p;
    WPEEvent *wpeEvent = wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view, WPE_INPUT_SOURCE_MOUSE, event->timestamp(),
        pointerModifiers(event->buttons(), event->modifiers()), p.x(), p.y(), delta.x(), delta.y());
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
}

void WebView::mouseReleaseEvent(QMouseEvent *event)
{
    WPEView *view = wpeView();
    if (!view)
        return;
    const QPointF p = event->position();
    WPEEvent *wpeEvent = wpe_event_pointer_button_new(WPE_EVENT_POINTER_UP, view, WPE_INPUT_SOURCE_MOUSE, event->timestamp(),
        pointerModifiers(event->buttons(), event->modifiers()), wpeButton(event->button()), p.x(), p.y(), 0);
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
}

void WebView::hoverMoveEvent(QHoverEvent *event)
{
    WPEView *view = wpeView();
    if (!view)
        return;
    const QPointF p = event->position();
    const QPointF delta = m_lastPointer ? p - *m_lastPointer : QPointF();
    m_lastPointer = p;
    WPEEvent *wpeEvent = wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view, WPE_INPUT_SOURCE_MOUSE, event->timestamp(),
        keyboardModifiers(event->modifiers()), p.x(), p.y(), delta.x(), delta.y());
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
}

void WebView::wheelEvent(QWheelEvent *event)
{
    WPEView *view = wpeView();
    if (!view) {
        event->ignore();
        return;
    }
    const QPointF p = event->position();
    const QPoint pixels = event->pixelDelta();
    const bool precise = !pixels.isNull();
    // WPE takes pixels for precise devices and wheel ticks (Qt: 120 per
    // tick) otherwise.
    const QPointF delta = precise ? QPointF(pixels) : QPointF(event->angleDelta()) / 120.0;
    WPEEvent *wpeEvent = wpe_event_scroll_new(view, WPE_INPUT_SOURCE_MOUSE, event->timestamp(),
        keyboardModifiers(event->modifiers()), delta.x(), delta.y(), precise, FALSE, p.x(), p.y());
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
    event->accept();
}

void WebView::touchEvent(QTouchEvent *event)
{
    WPEView *view = wpeView();
    if (!view) {
        event->ignore();
        return;
    }
    if (event->type() == QEvent::TouchBegin)
        forceActiveFocus(Qt::MouseFocusReason);
    const WPEModifiers modifiers = keyboardModifiers(event->modifiers());
    const bool cancel = event->type() == QEvent::TouchCancel;
    // One WPE event per changed point, each with its own state; WebKit
    // keeps the set of touches and its gesture controller turns them into
    // taps and scrolls when the page does not consume them.
    for (const QEventPoint &point : event->points()) {
        WPEEventType type = WPE_EVENT_NONE;
        if (cancel)
            type = WPE_EVENT_TOUCH_CANCEL;
        else {
            switch (point.state()) {
            case QEventPoint::Pressed: type = WPE_EVENT_TOUCH_DOWN; break;
            case QEventPoint::Updated: type = WPE_EVENT_TOUCH_MOVE; break;
            case QEventPoint::Released: type = WPE_EVENT_TOUCH_UP; break;
            default: continue; // Stationary
            }
        }
        if (type == WPE_EVENT_TOUCH_DOWN)
            m_touchIds.insert(point.id());
        else if (!m_touchIds.contains(point.id()))
            continue; // Never reported as down (began on another item).
        else if (type != WPE_EVENT_TOUCH_MOVE)
            m_touchIds.remove(point.id());
        const QPointF p = point.position();
        WPEEvent *wpeEvent = wpe_event_touch_new(type, view, WPE_INPUT_SOURCE_TOUCHSCREEN, event->timestamp(), modifiers,
            guint32(point.id()), p.x(), p.y());
        wpe_view_event(view, wpeEvent);
        wpe_event_unref(wpeEvent);
    }
    event->accept();
}

void WebView::touchUngrabEvent()
{
    // Another item took the touch: WebKit sees every point it knows of
    // cancelled.
    WPEView *view = wpeView();
    const QSet<int> ids = std::exchange(m_touchIds, {});
    if (!view)
        return;
    for (int id : ids) {
        WPEEvent *wpeEvent = wpe_event_touch_new(WPE_EVENT_TOUCH_CANCEL, view, WPE_INPUT_SOURCE_TOUCHSCREEN, 0,
            static_cast<WPEModifiers>(0), guint32(id), 0, 0);
        wpe_view_event(view, wpeEvent);
        wpe_event_unref(wpeEvent);
    }
}

void WebView::sendKey(QKeyEvent *event, bool press)
{
    WPEView *view = wpeView();
    if (!view) {
        event->ignore();
        return;
    }
    WPEEvent *wpeEvent = wpe_event_keyboard_new(press ? WPE_EVENT_KEYBOARD_KEY_DOWN : WPE_EVENT_KEYBOARD_KEY_UP, view,
        WPE_INPUT_SOURCE_KEYBOARD, event->timestamp(), keyboardModifiers(event->modifiers()),
        event->nativeScanCode(), keyvalFor(event));
    wpe_view_event(view, wpeEvent);
    wpe_event_unref(wpeEvent);
    event->accept();
}

void WebView::keyPressEvent(QKeyEvent *event)
{
    sendKey(event, true);
}

void WebView::keyReleaseEvent(QKeyEvent *event)
{
    sendKey(event, false);
}

void WebView::setCursorName(const char *name)
{
    setCursor(QCursor(cursorShape(name)));
}

// --- input method -----------------------------------------------------------

void WebView::imeFocusIn(WPEInputMethodContext *context)
{
    m_imContext = context;
    setFlag(ItemAcceptsInputMethod, true);
    QInputMethod *im = QGuiApplication::inputMethod();
    im->update(Qt::ImQueryAll);
    if (hasActiveFocus() && !(wpe_input_method_context_get_input_hints(context) & WPE_INPUT_HINT_INHIBIT_OSK))
        im->show();
}

void WebView::imeFocusOut(WPEInputMethodContext *context)
{
    if (context != m_imContext)
        return;
    m_imContext = nullptr;
    m_imSurrounding.clear();
    setFlag(ItemAcceptsInputMethod, false);
    QInputMethod *im = QGuiApplication::inputMethod();
    im->update(Qt::ImQueryAll);
    im->hide();
}

void WebView::imeCursorArea(int x, int y, int width, int height)
{
    m_imCursor = QRectF(x, y, width, height);
    QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
}

void WebView::imeSurrounding(const QString &text, int cursor, int anchor)
{
    m_imSurrounding = text;
    m_imCursorPos = cursor;
    m_imAnchorPos = anchor;
    QGuiApplication::inputMethod()->update(Qt::ImSurroundingText | Qt::ImCursorPosition | Qt::ImAnchorPosition);
}

void WebView::imeReset()
{
    QGuiApplication::inputMethod()->reset();
}

void WebView::inputMethodEvent(QInputMethodEvent *event)
{
    if (!m_imContext) {
        event->ignore();
        return;
    }
    if (event->replacementLength() > 0)
        imeDeleteSurrounding(m_imContext, event->replacementStart(), event->replacementLength());
    if (!event->commitString().isEmpty())
        imeCommit(m_imContext, event->commitString());
    int cursor = event->preeditString().size();
    for (const QInputMethodEvent::Attribute &attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor)
            cursor = attribute.start;
    }
    imeSetPreedit(m_imContext, event->preeditString(), cursor);
    event->accept();
}

QVariant WebView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled:
        return m_imContext != nullptr;
    case Qt::ImHints:
        return int(inputHints(m_imContext));
    case Qt::ImCursorRectangle:
        return m_imCursor;
    case Qt::ImSurroundingText:
        return m_imSurrounding;
    case Qt::ImCursorPosition:
        return m_imCursorPos;
    case Qt::ImAnchorPosition:
        return m_imAnchorPos;
    case Qt::ImEnterKeyType:
        if (m_imContext) {
            switch (wpe_input_method_context_get_input_purpose(m_imContext)) {
            case WPE_INPUT_PURPOSE_URL: return Qt::EnterKeyGo;
            case WPE_INPUT_PURPOSE_SEARCH: return Qt::EnterKeySearch;
            default: break;
            }
        }
        return Qt::EnterKeyDefault;
    default:
        return QQuickItem::inputMethodQuery(query);
    }
}

} // namespace omaweb
