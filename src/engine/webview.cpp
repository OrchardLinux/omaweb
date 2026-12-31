#include "webview.h"
#include "waylandsubsurface.h"

#include "../core/address.h"
#include "../core/devbuild.h"
#include "../core/pagehelpers.h"
#include "browserengine.h"

#include <EGL/egl.h>
#include <libpsl.h>

#include <QClipboard>
#include <QCursor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLineF>
#include <QMimeDatabase>
#include <QStandardPaths>
#include <QUrl>
#include <QInputMethod>
#include <QOpenGLContext>
#include <QScreen>
#include <QOpenGLFunctions>
#include <QPainter>
#include <QProcess>
#include <QQuickWindow>
#include <memory>
#include <QSGRenderNode>
#include <QSGRendererInterface>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QTemporaryDir>
#include <QTouchEvent>
#include <QtMath>

#include <algorithm>
#include <unistd.h>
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

// The short code an error page shows for a failed load, in the form other
// browsers use; the engine's own message where there is no such code.
QString loadErrorCode(const GError *error)
{
    if (!error)
        return {};
    if (error->domain == G_RESOLVER_ERROR)
        return QStringLiteral("net::ERR_NAME_NOT_RESOLVED");
    if (error->domain == G_IO_ERROR) {
        switch (error->code) {
        case G_IO_ERROR_CONNECTION_REFUSED: return QStringLiteral("net::ERR_CONNECTION_REFUSED");
        case G_IO_ERROR_TIMED_OUT: return QStringLiteral("net::ERR_TIMED_OUT");
        case G_IO_ERROR_HOST_UNREACHABLE: return QStringLiteral("net::ERR_ADDRESS_UNREACHABLE");
        case G_IO_ERROR_NETWORK_UNREACHABLE: return QStringLiteral("net::ERR_INTERNET_DISCONNECTED");
        case G_IO_ERROR_CONNECTION_CLOSED: return QStringLiteral("net::ERR_CONNECTION_CLOSED"); // = BROKEN_PIPE
        default: break;
        }
    }
    if (error->domain == G_TLS_ERROR)
        return QStringLiteral("net::ERR_SSL_PROTOCOL_ERROR");
    if (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_UNKNOWN_PROTOCOL))
        return QStringLiteral("net::ERR_UNKNOWN_URL_SCHEME");
    if (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_FILE_DOES_NOT_EXIST))
        return QStringLiteral("net::ERR_FILE_NOT_FOUND");
    return QString::fromUtf8(error->message);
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

// Owned by the scene graph, including on context loss and when a hidden
// window releases its renderer. The cache never holds a WPE buffer alive.
struct FrameTexture {
    unsigned id = 0;
    std::unique_ptr<QSGTexture> texture;
    std::weak_ptr<char> bufferLifetime;

    ~FrameTexture()
    {
        texture.reset();
        if (id) {
            if (auto *context = QOpenGLContext::currentContext())
                context->functions()->glDeleteTextures(1, &id);
        }
    }
};

std::weak_ptr<char> bufferLifetime(WPEBuffer *buffer)
{
    static const GQuark key = g_quark_from_static_string("omaweb-texture-lifetime");
    using Token = std::shared_ptr<char>;
    auto *token = static_cast<Token *>(g_object_get_qdata(G_OBJECT(buffer), key));
    if (!token) {
        token = new Token(std::make_shared<char>());
        g_object_set_qdata_full(G_OBJECT(buffer), key, token, [](gpointer p) { delete static_cast<Token *>(p); });
    }
    return *token;
}

// A resize (the keyboard opening, a rotation) reaches WebKit before its frame
// at the new size comes back. Until then the last frame is shown at its own
// scale, from the top left and cut to the view, never stretched to the new
// size. A difference of a pixel from rounding still fills the view.
bool frameFitsView(const QRectF &bounds, const QSize &frame, qreal scale)
{
    if (frame.isEmpty() || scale <= 0)
        return true;
    return qAbs(frame.width() / scale - bounds.width()) <= 1 && qAbs(frame.height() / scale - bounds.height()) <= 1;
}

QRectF unstretchedRect(const QRectF &bounds, const QSize &frame, qreal scale)
{
    if (frameFitsView(bounds, frame, scale))
        return bounds;
    return QRectF(bounds.topLeft(), QSizeF(qMin(bounds.width(), frame.width() / scale), qMin(bounds.height(), frame.height() / scale)));
}

class FrameNode : public QSGSimpleTextureNode
{
public:
    FrameNode() { setFiltering(QSGTexture::Linear); }

    bool bindBuffer(WPEBuffer *buffer, WPEBuffer *committed, QQuickWindow *window,
                    const QSize &size, bool opaque, bool cache, QString *problem)
    {
        auto frame = cache ? m_buffers.value(buffer) : m_single;
        if (cache && frame && !frame->bufferLifetime.expired()
            && frame->texture->textureSize() == size && frame->texture->hasAlphaChannel() == !opaque) {
            show(frame);
            return true;
        }

        if (cache)
            collectExpired();
        GError *error = nullptr;
        void *image = wpe_buffer_import_to_egl_image(buffer, &error);
        auto *context = QOpenGLContext::currentContext();
        if (!image || !context || !imageTargetTexture2DOES()) {
            *problem = QString::fromUtf8(error ? error->message : "cannot bind EGL images (GL_OES_EGL_image)");
            g_clear_error(&error);
            return false;
        }
        if (!frame || cache)
            frame = std::make_shared<FrameTexture>();
        auto *gl = context->functions();
        if (!frame->id) {
            gl->glGenTextures(1, &frame->id);
            gl->glBindTexture(GL_TEXTURE_2D, frame->id);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        } else
            gl->glBindTexture(GL_TEXTURE_2D, frame->id);
        imageTargetTexture2DOES()(GL_TEXTURE_2D, image);
        gl->glBindTexture(GL_TEXTURE_2D, 0);
        if (!frame->texture || frame->texture->textureSize() != size || frame->texture->hasAlphaChannel() == opaque) {
            auto *wrapper = QNativeInterface::QSGOpenGLTexture::fromNative(frame->id, window, size,
                opaque ? QQuickWindow::CreateTextureOptions() : QQuickWindow::TextureHasAlphaChannel);
            if (!wrapper) {
                *problem = QStringLiteral("cannot wrap the EGL image texture");
                return false;
            }
            useTexture(wrapper);
            frame->texture.reset(wrapper);
        }
        if (cache) {
            frame->bufferLifetime = bufferLifetime(buffer);
            if (m_buffers.size() >= 8 && !m_buffers.contains(buffer)) {
                auto it = m_buffers.begin();
                while (it.key() == committed || it.value() == m_active)
                    ++it;
                m_buffers.erase(it);
            }
            m_buffers.insert(buffer, frame);
        } else {
            m_single = frame;
            markDirty(DirtyMaterial);
        }
        show(frame);
        return true;
    }

    void collectExpired()
    {
        // A finalizer on any thread can expire the token, including before
        // a new buffer is allocated at the same address.
        m_buffers.removeIf([](auto entry) { return entry.value()->bufferLifetime.expired(); });
    }

    void upload(QQuickWindow *window, const QImage &image)
    {
        auto frame = std::make_shared<FrameTexture>();
        frame->texture.reset(window->createTextureFromImage(image));
        if (frame->texture)
            show(frame);
    }

private:
    void show(const std::shared_ptr<FrameTexture> &frame)
    {
        if (texture() != frame->texture.get())
            useTexture(frame->texture.get());
        m_active = frame;
    }

    // setTexture() works the texture coordinates out again for the new
    // texture's size, but marks only the material dirty, so the renderer
    // keeps the vertices it uploaded before. setRect() and setSourceRect()
    // do not help when the rectangles stay the same: after the view shrank,
    // the last frame's cut-out is as large as the first new frame. That
    // frame was then drawn with the old coordinates, stretched, until the
    // next resize.
    void useTexture(QSGTexture *next)
    {
        setTexture(next);
        const QSize size = next->textureSize();
        if (std::exchange(m_textureSize, size) != size)
            markDirty(DirtyGeometry);
    }

    QSize m_textureSize;
    QHash<WPEBuffer *, std::shared_ptr<FrameTexture>> m_buffers;
    std::shared_ptr<FrameTexture> m_single;
    std::shared_ptr<FrameTexture> m_active;
};

} // namespace

// Tiles borrow this image until the next sync or scene graph teardown.
struct FrameTiles : QSGNode {
    QImage image;
};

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
        // The clip region is in device coordinates: set it before the
        // transform, or it is transformed too (alternate bands came out
        // black on a 2x screen).
        if (const QRegion *clip = state->clipRegion(); clip && !clip->isEmpty())
            painter->setClipRegion(*clip, Qt::ReplaceClip);
        painter->setTransform(matrix()->toTransform());
        painter->setOpacity(inheritedOpacity());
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
    connect(this, &QQuickItem::opacityChanged, this, &WebView::updateSurfaceMapping);
    connect(this, &WebView::errorChanged, this, &WebView::updateSurfaceMapping);
    connect(this, &WebView::trimmedChanged, this, &WebView::updateSurfaceMapping);
    m_longPressTimer.setSingleShot(true);
    m_longPressTimer.setInterval(500);
    connect(&m_longPressTimer, &QTimer::timeout, this, &WebView::longPress);
}

WebView::~WebView()
{
    destroyWebView();
}

// --- properties -------------------------------------------------------------

QString WebView::url() const
{
    if (!m_webView)
        return m_pendingUri;
    // A load that failed before committing leaves WebKit on the previous
    // address; the bar shows the one that failed, with its error page.
    if (!m_errorKind.isEmpty() && !m_failedUri.isEmpty())
        return m_failedUri;
    // Stopping or losing the page process clears WebKit's URI; keep the last
    // address so the bar (and Reload) stay on the page until a new load.
    if (m_trimmed && !m_trimmedUri.isEmpty())
        return m_trimmedUri;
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
    const QString target = uri;
    const bool wasTrimmed = std::exchange(m_trimmed, false);
    if (wasTrimmed)
        m_trimmedUri.clear();
    forceActiveFocus();
    applyUserAgentFor(omaweb::siteHost(target));
    webkit_web_view_load_uri(m_webView, target.toUtf8().constData());
    if (wasTrimmed) {
        Q_EMIT trimmedChanged();
        Q_EMIT urlChanged();
    }
}

// The destination's user agent goes with the history navigation itself.
static QString historySite(WebKitBackForwardListItem *item)
{
    return item ? omaweb::siteHost(QString::fromUtf8(webkit_back_forward_list_item_get_uri(item))) : QString();
}

void WebView::goBack()
{
    if (!m_webView)
        return;
    auto *item = webkit_back_forward_list_get_back_item(webkit_web_view_get_back_forward_list(m_webView));
    if (!item)
        return;
    const bool wasTrimmed = std::exchange(m_trimmed, false);
    if (wasTrimmed)
        m_trimmedUri.clear();
    applyUserAgentFor(historySite(item));
    webkit_web_view_go_back(m_webView);
    if (wasTrimmed) {
        Q_EMIT trimmedChanged();
        Q_EMIT urlChanged();
    }
}

void WebView::goForward()
{
    if (!m_webView)
        return;
    auto *item = webkit_back_forward_list_get_forward_item(webkit_web_view_get_back_forward_list(m_webView));
    if (!item)
        return;
    const bool wasTrimmed = std::exchange(m_trimmed, false);
    if (wasTrimmed)
        m_trimmedUri.clear();
    applyUserAgentFor(historySite(item));
    webkit_web_view_go_forward(m_webView);
    if (wasTrimmed) {
        Q_EMIT trimmedChanged();
        Q_EMIT urlChanged();
    }
}

void WebView::reload()
{
    if (!m_webView)
        return;
    if (m_trimmed) {
        restore();
        return;
    }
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

bool WebView::desktopPages() const
{
    auto *engine = BrowserEngine::instance();
    return engine && engine->desktopPages(siteHost());
}

// A choice equal to the browser's default is forgotten, so the site follows
// the default again if that changes.
void WebView::setDesktopPages(bool desktop)
{
    auto *engine = BrowserEngine::instance();
    const QString host = siteHost();
    if (!engine || host.isEmpty())
        return;
    const std::optional<bool> choice = desktop == engine->desktopPagesDefault() ? std::nullopt : std::optional<bool>(desktop);
    QString error;
    if (!engine->desktopPagesPrefs().setChoice(host, choice, &error)) {
        qWarning("omaweb: saving the desktop pages choice: %s", qPrintable(error));
        return;
    }
    Q_EMIT desktopPagesChanged();
    if (applyUserAgentFor(host)) {
        if (m_trimmed && m_mapped)
            restore();
        else
            reloadForNewSettings();
    }
}

// The site's user agent in this view's settings; true when it changed. It
// applies to the next request: a main-frame load starting now, or the
// page's later requests.
bool WebView::applyUserAgentFor(const QString &host)
{
    auto *engine = BrowserEngine::instance();
    auto *s = settings();
    if (!engine || !s)
        return false;
    const QByteArray agent = engine->userAgentFor(host);
    if (agent == webkit_settings_get_user_agent(s))
        return false;
    webkit_settings_set_user_agent(s, agent.constData());
    return true;
}

bool WebView::webGPUAvailable() const
{
    auto *engine = BrowserEngine::instance();
    return engine && engine->webGPUAvailable();
}

bool WebView::webGPU() const
{
    auto *engine = BrowserEngine::instance();
    return engine && engine->webGPU();
}

bool WebView::setWebGPU(bool enabled)
{
    auto *engine = BrowserEngine::instance();
    return engine && engine->setWebGPU(enabled);
}

static void applyWebGPU(WebKitSettings *settings, bool enabled)
{
    WebKitFeatureList *features = webkit_settings_get_all_features();
    if (auto *feature = webkit_feature_list_find(features, "WebGPU"))
        webkit_settings_set_feature_enabled(settings, feature, enabled);
    webkit_feature_list_unref(features);
}

namespace {
QString registrableDomain(const QString &host);
}

void WebView::setCodecState(const QString &state)
{
    if (state == m_codecState)
        return;
    m_codecState = state;
    Q_EMIT codecStateChanged();
}

// Omarchy's own way for an app to install packages: omarchy-pkg-add-curated,
// which, without a terminal, has polkit ask for the password (Omarchy A's
// password window) and pacman install them. Where Omarchy's pin does not
// ship it yet, the same command it runs: pkexec pacman, never sudo.
void WebView::installCodecs()
{
    const QStringList packages = BrowserEngine::missingMediaPackages(true);
    if (m_codecState != QLatin1String("missing"))
        return;
    if (packages.isEmpty()) {
        setCodecState(QStringLiteral("installed"));
        return;
    }
    auto *process = new QProcess(this);
    process->setStandardInputFile(QProcess::nullDevice());
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    const QString curated = QStandardPaths::findExecutable(QStringLiteral("omarchy-pkg-add-curated"));
    if (!curated.isEmpty()) {
        process->setProgram(curated);
        process->setArguments(packages);
    } else {
        process->setProgram(QStringLiteral("pkexec"));
        process->setArguments(QStringList{QStringLiteral("/usr/bin/pacman"), QStringLiteral("-S"), QStringLiteral("--noconfirm"),
                                  QStringLiteral("--needed"), QStringLiteral("--")} + packages);
    }
    connect(process, &QProcess::finished, this, [this, process](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        // A dismissed password window (pkexec's 126) or a failed install:
        // Install again.
        const bool done = status == QProcess::NormalExit && code == 0 && BrowserEngine::missingMediaPackages(true).isEmpty();
        if (!done)
            qWarning("omaweb: installing the video codecs ended with %d", code);
        setCodecState(done ? QStringLiteral("installed") : QStringLiteral("missing"));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        qWarning("omaweb: cannot start %s", qPrintable(process->program()));
        process->deleteLater();
        setCodecState(QStringLiteral("missing"));
    });
    setCodecState(QStringLiteral("installing"));
    process->start();
}

void WebView::reloadWithCodecs()
{
    if (!m_webView)
        return;
    setCodecState({});
    // GStreamer reads its plugins when the page process starts.
    trimWebProcess();
    restore();
}

// WebKit names a site's data by its registrable domain (example.co.uk for
// www.example.co.uk); a host without one (an address, localhost) by itself.
void WebView::clearSiteData(bool allSites)
{
    auto *engine = BrowserEngine::instance();
    if (!engine || !engine->networkSession() || !m_webView)
        return;
    WebKitWebsiteDataManager *manager = webkit_network_session_get_website_data_manager(engine->networkSession());
    QPointer<WebView> self(this);
    const auto reloadAfter = [self] {
        if (self && self->m_webView && (!self->m_trimmed || self->m_mapped))
            self->reload();
    };
    using Done = std::function<void()>;
    if (allSites) {
        webkit_website_data_manager_clear(manager, WEBKIT_WEBSITE_DATA_ALL, 0, nullptr,
            +[](GObject *source, GAsyncResult *result, gpointer data) {
                std::unique_ptr<Done> done(static_cast<Done *>(data));
                GError *error = nullptr;
                if (!webkit_website_data_manager_clear_finish(WEBKIT_WEBSITE_DATA_MANAGER(source), result, &error)) {
                    qWarning("omaweb: clearing site data: %s", error ? error->message : "");
                    g_clear_error(&error);
                }
                (*done)();
            }, new Done(reloadAfter));
        return;
    }
    const QString host = siteHost();
    if (host.isEmpty())
        return;
    const QString domain = registrableDomain(host);
    struct Request {
        QStringList names;
        Done done;
    };
    auto *request = new Request{{host, domain}, reloadAfter};
    webkit_website_data_manager_fetch(manager, WEBKIT_WEBSITE_DATA_ALL, nullptr,
        +[](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<Request> request(static_cast<Request *>(data));
            auto *manager = WEBKIT_WEBSITE_DATA_MANAGER(source);
            GError *error = nullptr;
            GList *all = webkit_website_data_manager_fetch_finish(manager, result, &error);
            if (error) {
                qWarning("omaweb: reading site data: %s", error->message);
                g_clear_error(&error);
            }
            GList *site = nullptr;
            for (GList *item = all; item; item = item->next) {
                auto *data = static_cast<WebKitWebsiteData *>(item->data);
                if (request->names.contains(QString::fromUtf8(webkit_website_data_get_name(data))))
                    site = g_list_prepend(site, data);
            }
            if (!site) {
                g_list_free_full(all, reinterpret_cast<GDestroyNotify>(webkit_website_data_unref));
                request->done();
                return;
            }
            webkit_website_data_manager_remove(manager, WEBKIT_WEBSITE_DATA_ALL, site, nullptr,
                +[](GObject *source, GAsyncResult *result, gpointer data) {
                    std::unique_ptr<Done> done(static_cast<Done *>(data));
                    GError *error = nullptr;
                    if (!webkit_website_data_manager_remove_finish(WEBKIT_WEBSITE_DATA_MANAGER(source), result, &error)) {
                        qWarning("omaweb: clearing site data: %s", error ? error->message : "");
                        g_clear_error(&error);
                    }
                    (*done)();
                }, new Done(std::move(request->done)));
            g_list_free(site);
            g_list_free_full(all, reinterpret_cast<GDestroyNotify>(webkit_website_data_unref));
        }, request);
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
    reload();
}

void WebView::trimWebProcess()
{
    if (!m_webView || m_trimmed)
        return;
    m_trimmedUri = url();
    m_trimmed = true;
    webkit_web_view_stop_loading(m_webView);
    webkit_web_view_terminate_web_process(m_webView);
    releaseFrameBuffers();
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
        updateSurfaceGeometry();
        break;
    default:
        break;
    }
}

void WebView::attachToWindow(QQuickWindow *window)
{
    if (window == m_window || !isComponentComplete())
        return;
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    if (m_subsurface)
        m_subsurface->setWindow(window);
    updateMapped();
    if (!window)
        return;
    connect(window, &QWindow::windowStateChanged, this, &WebView::updateFullscreenState);
    connect(window, &QWindow::screenChanged, this, &WebView::followScreen);
    followScreen();
    connect(window, &QQuickWindow::frameSwapped, this, [this] {
        if (m_ackQueued.fetchAndStoreOrdered(0))
            frameShown();
    }, Qt::QueuedConnection);
    // With explicit sync, WebKit may write into a buffer as soon as it is
    // released; the release fence makes it wait for the GPU's last read.
    connect(window, &QQuickWindow::afterRendering, this, [this] {
        auto *engine = BrowserEngine::instance();
        if (!engine || engine->mode() != RenderMode::OpenGL || !engine->display() || !wpe_display_use_explicit_sync(engine->display()))
            return;
        if (const int previous = m_releaseFence.fetchAndStoreOrdered(createReleaseFence()); previous >= 0)
            close(previous);
    }, Qt::DirectConnection);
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

#ifdef OMAWEB_DEVELOPER_BUILD
// Developer builds: --info and --eval on a browser started with
// --enable-control.

// WPE 2.54 does not expose the PID of a view. Walk our children (including
// the sandbox launcher) on request. With several page processes the PID is
// ambiguous, so report zero instead of attributing another window's work.
static qint64 webProcessPid()
{
    QList<qint64> pending{QCoreApplication::applicationPid()};
    qint64 found = 0;
    while (!pending.isEmpty()) {
        const QString base = QStringLiteral("/proc/%1/").arg(pending.takeLast());
        const QDir tasks(base + QStringLiteral("task"));
        for (const QString &tid : tasks.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            QFile children(tasks.filePath(tid + QStringLiteral("/children")));
            if (!children.open(QIODevice::ReadOnly))
                continue;
            for (const QByteArray &child : children.readAll().simplified().split(' ')) {
                const qint64 pid = child.toLongLong();
                if (!pid)
                    continue;
                QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
                if (!comm.open(QIODevice::ReadOnly))
                    continue;
                const QByteArray name = comm.readAll().trimmed();
                if (name == "WPEWebProcess") {
                    if (found && found != pid)
                        return 0;
                    found = pid;
                } else if (name == "bwrap")
                    pending.append(pid);
            }
        }
    }
    return found;
}

QJsonObject WebView::infoSnapshot() const
{
    return {{"url", url()}, {"title", title()}, {"loading", loading()}, {"progress", progress()},
            {"renderPath", renderPath()}, {"waylandSubsurface", m_subsurfaceActive}, {"renderProblem", renderProblem()}, {"ready", ready()},
            {"webProcessPid", m_webView && !trimmed() ? webProcessPid() : 0}};
}

void WebView::evaluateJavaScript(const QString &script, ScriptReply done)
{
    if (!m_webView || trimmed())
        return done(false, QStringLiteral("no active page"));
    webkit_web_view_call_async_javascript_function(m_webView, script.toUtf8(), -1, nullptr, nullptr, nullptr, nullptr,
        [](GObject *source, GAsyncResult *result, gpointer data) {
            std::unique_ptr<ScriptReply> reply(static_cast<ScriptReply *>(data));
            GError *error = nullptr;
            JSCValue *value = webkit_web_view_call_async_javascript_function_finish(WEBKIT_WEB_VIEW(source), result, &error);
            if (!value) {
                (*reply)(false, QString::fromUtf8(error ? error->message : "JavaScript evaluation failed"));
                g_clear_error(&error);
                return;
            }
            gchar *json = jsc_value_is_undefined(value) ? g_strdup("null") : jsc_value_to_json(value, 0);
            (*reply)(json != nullptr, json ? QString::fromUtf8(json) : QStringLiteral("result cannot be serialized as JSON"));
            g_free(json);
            g_object_unref(value);
        }, new ScriptReply(std::move(done)));
}
#endif

#ifdef OMAWEB_DEVELOPER_BUILD
// Developer builds: OMAWEB_WEBGL=0, OMAWEB_DEVTOOLS=1 (or WebKit's inspector
// server variables), OMAWEB_COMPOSITOR=texmap|skia and OMAWEB_WPE_FEATURES,
// a comma-separated list of +Feature or -Feature.
static void applyDeveloperSwitches(WebKitSettings *settings)
{
    if (qgetenv("OMAWEB_WEBGL") == "0")
        webkit_settings_set_enable_webgl(settings, FALSE);
    webkit_settings_set_enable_developer_extras(settings, qgetenv("OMAWEB_DEVTOOLS") == "1"
        || !qEnvironmentVariableIsEmpty("WEBKIT_INSPECTOR_HTTP_SERVER") || !qEnvironmentVariableIsEmpty("WEBKIT_INSPECTOR_SERVER"));
    QList<QByteArray> overrides = qgetenv("OMAWEB_WPE_FEATURES").split(',');
    const auto compositor = qgetenv("OMAWEB_COMPOSITOR");
    if (compositor == "texmap")
        overrides.prepend("-UseSkiaForComposition");
    else if (compositor == "skia")
        overrides.prepend("+UseSkiaForComposition");
    if (overrides.size() == 1 && overrides.first().isEmpty())
        return;

    WebKitFeatureList *features = webkit_settings_get_all_features();
    for (QByteArray entry : overrides) {
        entry = entry.trimmed();
        if (entry.isEmpty())
            continue;
        const bool enabled = entry.startsWith('+');
        auto *feature = webkit_feature_list_find(features, entry.constData() + 1);
        if (!feature || (!enabled && !entry.startsWith('-'))) {
            qWarning("omaweb: unknown WPE feature override: %s", entry.constData());
            continue;
        }
        webkit_settings_set_feature_enabled(settings, feature, enabled);
    }
    webkit_feature_list_unref(features);
}
#endif

static void enableFeatures(WebKitSettings *settings, std::initializer_list<const char *> identifiers)
{
    WebKitFeatureList *features = webkit_settings_get_all_features();
    for (const char *identifier : identifiers) {
        if (auto *feature = webkit_feature_list_find(features, identifier))
            webkit_settings_set_feature_enabled(settings, feature, TRUE);
    }
    webkit_feature_list_unref(features);
}

static void disableFeatures(WebKitSettings *settings, std::initializer_list<const char *> identifiers)
{
    WebKitFeatureList *features = webkit_settings_get_all_features();
    for (const char *identifier : identifiers) {
        if (auto *feature = webkit_feature_list_find(features, identifier))
            webkit_settings_set_feature_enabled(settings, feature, FALSE);
    }
    webkit_feature_list_unref(features);
}

// A paused <video> leaving fullscreen through its media controls
// (webkitExitFullscreen(), which rebuilds the element's compositing layer)
// has no new frame for its rebuilt layer: the box stays empty until
// playback resumes. The cause is in WebKit 2.54, not in Omaweb's frame
// path (which shows WebKit's composited page as it comes): its GStreamer
// player keeps the video's layer buffer proxy and hands it a frame only when
// a new sample arrives, so the layer that replaces the fullscreen one gets
// none while the video is paused. Upstream WebKit fixed it after 2.54
// (e1e9845061, "Move ownership of CoordinatedPlatformLayerBufferProxy from
// media player to graphics layer": a new proxy starts with the current
// frame), and there is no API to ask WebKit for the frame again.
//
// So the frame is drawn again the only way a page can: a quarter second
// after such an exit the video is sought a step away (backwards, clear of
// the end) and back to where it was paused; a seek to the time it shows
// draws nothing. The position is noted while fullscreen: read at the exit,
// it was the clip's end. Only a <video> that was itself the fullscreen
// element is repaired (wrapper players keep their frame), in the page or a
// same-origin frame of it. Play, a new source, a seek it did not make or a
// seek in progress stops the repair.
//
// The script runs only in a page that goes fullscreen, when it does
// (enter-fullscreen), once per document, in an isolated world the page
// cannot reach; no other page parses anything.
static const char fullscreenRestoreScript[] =
    "(() => {"
    " if (window.omawebFullscreenWatch) return;"
    " window.omawebFullscreenWatch = true;"
    " const STEP = 0.25, SAME = 0.01, HAVE_CURRENT_DATA = 2;"
    " let current = null, video = null, position = null, unwatch = null, cancel = null;"
    " const listen = (target, types, handler, signal) => {"
    "  for (const type of types)"
    "   target.addEventListener(type, event => { if (event.isTrusted) handler(); }, { capture: true, signal });"
    " };"
    // The innermost fullscreen element, through same-origin frames.
    " const fullscreenElement = () => {"
    "  let doc = document, element = null;"
    "  for (;;) {"
    "   const inner = doc.fullscreenElement || doc.webkitFullscreenElement || null;"
    "   if (!inner) return element;"
    "   element = inner;"
    "   let child = null;"
    "   if (inner.localName === 'iframe') try { child = inner.contentDocument; } catch (e) {}"
    "   if (!child) return element;"
    "   doc = child;"
    "  }"
    " };"
    " const note = () => { position = video.paused && !video.ended && !video.seeking ? video.currentTime : null; };"
    " const seekable = (video, time) => {"
    "  for (let i = 0; i < video.seekable.length; ++i)"
    "   if (video.seekable.start(i) <= time && time <= video.seekable.end(i)) return true;"
    "  return false;"
    " };"
    " const restore = (video, position) => {"
    "  const listening = new AbortController();"
    "  let wrote = null, timer = 0;"
    "  const stop = () => { clearTimeout(timer); listening.abort(); cancel = null; };"
    "  const seek = time => { wrote = time; video.currentTime = time; };"
    "  cancel = stop;"
    "  listen(video, ['play', 'emptied'], stop, listening.signal);"
    "  listen(video, ['seeking'], () => { if (wrote === null || Math.abs(video.currentTime - wrote) > SAME) stop(); }, listening.signal);"
    "  listen(video, ['seeked'], () => {"
    "   if (wrote === null || video.seeking || wrote === position) return stop();"
    "   seek(position);"
    "  }, listening.signal);"
    "  timer = setTimeout(() => {"
    "   const away = position >= STEP ? position - STEP : position + STEP;"
    "   if (!video.isConnected || !video.paused || video.seeking"
    "       || video.readyState < HAVE_CURRENT_DATA"
    "       || (away > position && !(away + STEP <= video.duration))"
    "       || !seekable(video, away) || !seekable(video, position)) return stop();"
    "   seek(away);"
    "  }, 250);"
    " };"
    " const changed = () => {"
    "  const element = fullscreenElement();"
    "  if (element === current) return;"
    "  if (cancel) cancel();"
    "  if (unwatch) unwatch();"
    "  const left = video, where = position;"
    "  current = element;"
    "  video = element && element.localName === 'video' ? element : null;"
    "  position = unwatch = null;"
    "  if (video) {"
    "   const watching = new AbortController();"
    "   unwatch = () => watching.abort();"
    "   listen(video, ['seeking', 'emptied'], () => { position = null; }, watching.signal);"
    "   listen(video, ['pause', 'play', 'seeked', 'ended'], note, watching.signal);"
    "   note();"
    "  }"
    "  if (!element && left && where !== null && !left.seeking) restore(left, where);"
    " };"
    // fullscreenchange reaches the top document for a frame's element too.
    " listen(window, ['fullscreenchange', 'webkitfullscreenchange'], changed);"
    " listen(window, ['pagehide'], () => {"
    "  if (cancel) cancel();"
    "  if (unwatch) unwatch();"
    "  current = video = position = unwatch = null;"
    " });"
    // WebKit may have made the element fullscreen before this ran.
    " changed();"
    "})();";

void WebView::watchFullscreenVideo()
{
    if (m_webView)
        webkit_web_view_evaluate_javascript(m_webView, fullscreenRestoreScript, -1, "omaweb", nullptr, nullptr, nullptr, nullptr);
}

// Only while video packages are missing (nothing is injected otherwise):
// the first media element that fails to decode tells the user which
// packages to install, once per launch. Network and missing-file errors
// (MEDIA_ERR_NETWORK, a 404) say nothing about codecs and are ignored. Once
// the notice was shown no view injects the listener again.
static bool s_mediaNoticeShown = false;

void WebView::watchForMedia()
{
    if (s_mediaNoticeShown)
        return;
    static const char script[] =
        "document.addEventListener('error', function watch(event) {"
        " const error = event.target instanceof HTMLMediaElement ? event.target.error : null;"
        " if (!error) return;"
        " const message = String(error.message || '');"
        " const codec = error.code === MediaError.MEDIA_ERR_DECODE"
        "  || (error.code === MediaError.MEDIA_ERR_SRC_NOT_SUPPORTED"
        "      && !/\\b(404|403|410|not found|forbidden|http|network)\\b/i.test(message));"
        " if (!codec) return;"
        " document.removeEventListener('error', watch, true);"
        " window.webkit.messageHandlers.omawebMedia.postMessage(error.code);"
        " }, true);";
    webkit_user_content_manager_register_script_message_handler(m_contentManager, "omawebMedia", nullptr);
    g_signal_connect(m_contentManager, "script-message-received::omawebMedia",
        G_CALLBACK(+[](WebKitUserContentManager *, JSCValue *, WebView *self) {
            if (!std::exchange(s_mediaNoticeShown, true))
                self->setCodecState(QStringLiteral("missing"));
            self->stopWatchingForMedia();
        }), this);
    m_mediaWatch = webkit_user_script_new(script, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, nullptr, nullptr);
    webkit_user_content_manager_add_script(m_contentManager, m_mediaWatch);
}

void WebView::stopWatchingForMedia()
{
    if (!m_mediaWatch)
        return;
    if (m_contentManager) {
        webkit_user_content_manager_remove_script(m_contentManager, m_mediaWatch);
        g_signal_handlers_disconnect_matched(m_contentManager, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, this);
        webkit_user_content_manager_unregister_script_message_handler(m_contentManager, "omawebMedia", nullptr);
    }
    webkit_user_script_unref(std::exchange(m_mediaWatch, nullptr));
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

#ifdef OMAWEB_DEVELOPER_BUILD
    if (!engine->cookiesReady()) {
        connect(engine, &BrowserEngine::cookiesSeeded, this, &WebView::createWebView, Qt::UniqueConnection);
        return;
    }
#endif
    WebKitSettings *settings = webkit_settings_new();
    webkit_settings_set_user_agent(settings, engine->userAgentFor(omaweb::siteHost(m_pendingUri)).constData());
    webkit_settings_set_enable_smooth_scrolling(settings, FALSE);
    // Media plays only after a tap (Berkay Kösebay, omarchy-a#193).
    const bool autoplay = OMAWEB_DEV_SWITCH("OMAWEB_ALLOW_AUTOPLAY") == "1";
    webkit_settings_set_media_playback_requires_user_gesture(settings, !autoplay);
    webkit_settings_set_enable_media(settings, TRUE);
    webkit_settings_set_media_playback_allows_inline(settings, TRUE);
    // Streaming sites pick formats through Media Source and Media Capabilities.
    webkit_settings_set_enable_mediasource(settings, TRUE);
    webkit_settings_set_enable_media_capabilities(settings, TRUE);
    if (engine->webGPUAvailable())
        applyWebGPU(settings, engine->webGPU());
    // navigator.storage: sites can see their quota (estimate) and ask to
    // keep their data (persist), as games that cache large assets do.
    enableFeatures(settings, {"StorageAPI", "StorageAPIEstimate"});
    // On the A8 (T7000) and A8X (T7001), which draw OpenGL on Mesa's powervr
    // Vulkan through Zink, WebKit's GPU path shows a blank page: Mesa's G5P
    // compiler refuses its fragment shaders ("G5P refuses: fragment shader:
    // ... encoder rejects the fields (A8 no-perspective iterator not
    // captured)") and the pipeline is drawn without programs. Paint on the
    // CPU there: HardwareAcceleration off and AcceleratedCompositing off.
    // Either one on takes the GPU path and the shaders are refused;
    // UseSkiaForComposition is not the cause (on with the two off, pages
    // render on the j97). The other powervr boards keep the GPU path: the A7
    // does not hit the refusal and the A9 and A10 have no omaweb runs here.
    // Mesa's pvr has a fix for the refusal (OrchardLinux/mesa#199); once it
    // lands this switch can go.
    bool powervrA8 = false;
    for (const QString &node : QDir(QStringLiteral("/sys/class/drm")).entryList({QStringLiteral("renderD*")}, QDir::Dirs)) {
        const QString device = QStringLiteral("/sys/class/drm/") + node + QStringLiteral("/device");
        if (QFileInfo(QFile::symLinkTarget(device + QStringLiteral("/driver"))).fileName() != QLatin1String("powervr"))
            continue;
        QFile compatible(device + QStringLiteral("/of_node/compatible"));
        if (!compatible.open(QIODevice::ReadOnly))
            continue;
        const QByteArray compat = compatible.readAll();
        if (compat.contains("apple,t7000-gpu") || compat.contains("apple,t7001-gpu")) {
            powervrA8 = true;
            break;
        }
    }
    if (powervrA8)
        disableFeatures(settings, {"HardwareAcceleration", "AcceleratedCompositing"});
#ifdef OMAWEB_DEVELOPER_BUILD
    applyDeveloperSwitches(settings);
#endif
    const auto pageCache = OMAWEB_DEV_SWITCH("OMAWEB_PAGE_CACHE");
    m_pageCacheDefault = pageCache == "1" || (pageCache != "0" && !BrowserEngine::lowMemoryDevice());

    m_contentManager = webkit_user_content_manager_new();
    if (!BrowserEngine::missingMediaPackages().isEmpty())
        watchForMedia();
    WebKitWebsitePolicies *policies = webkit_website_policies_new_with_policies("autoplay", autoplay ? WEBKIT_AUTOPLAY_ALLOW : WEBKIT_AUTOPLAY_DENY, nullptr);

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
    if (auto *display = engine->wayland()) {
        m_subsurface = std::make_unique<WaylandSubsurface>(*display, view);
        m_subsurface->setAbove(m_aboveChrome);
        m_subsurface->setWindow(m_window);
        updateSurfaceGeometry();
    }
    followScreen();
    updateFullscreenState();
    setViewScale(view, m_window->effectiveDevicePixelRatio());
    updateSize();
    setViewActive(view, m_window->isActive());
    if (hasActiveFocus())
        wpe_view_focus_in(view);
    connectSignals();
    connect(engine, &BrowserEngine::filterChanged, this, [this] { applyFilter(m_filterHost); });
    connect(engine, &BrowserEngine::webGPUChanged, this, [this, engine] {
        Q_EMIT webGPUChanged();
        if (auto *s = this->settings(); s && engine->webGPUAvailable()) {
            applyWebGPU(s, engine->webGPU());
            reloadForNewSettings();
        }
    });
    // Known once the probe has answered: a choice saved earlier applies from
    // the next page on, without reloading this one.
    connect(engine, &BrowserEngine::webGPUAvailableChanged, this, [this, engine] {
        if (auto *s = this->settings())
            applyWebGPU(s, engine->webGPU());
        Q_EMIT webGPUAvailableChanged();
        Q_EMIT webGPUChanged();
    });
    // Off the first page's critical path.
    QTimer::singleShot(5000, engine, &BrowserEngine::probeWebGPU);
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
    closePopups();
    releaseDownload();
    g_clear_object(&m_certificate);
    if (auto *engine = BrowserEngine::instance(); engine && engine->networkSession())
        g_signal_handlers_disconnect_by_data(engine->networkSession(), this);
    g_signal_handlers_disconnect_by_data(m_webView, this);
    g_signal_handlers_disconnect_by_data(webkit_web_view_get_back_forward_list(m_webView), this);
    WPEView *view = wpeView();
    m_subsurface.reset();
    setViewSink(view, nullptr);
    for (WPEBuffer **buffer : {&m_pending, &m_inFlight, &m_committed}) {
        if (*buffer) {
            g_object_unref(*buffer);
            *buffer = nullptr;
        }
    }
    g_clear_object(&m_webView);
    if (const int fence = m_releaseFence.fetchAndStoreOrdered(-1); fence >= 0)
        close(fence);
    stopWatchingForMedia();
    g_clear_object(&m_contentManager);
}

void WebView::connectSignals()
{
    g_signal_connect(m_webView, "enter-fullscreen", G_CALLBACK(+[](WebKitWebView *, WebView *self) -> gboolean {
        self->watchFullscreenVideo();
        self->setPageFullscreen(true);
        return FALSE; // WPE asks the toplevel (setFullscreen below)
    }), this);
    g_signal_connect(m_webView, "leave-fullscreen", G_CALLBACK(+[](WebKitWebView *, WebView *self) -> gboolean {
        self->setPageFullscreen(false);
        return FALSE;
    }), this);
    g_signal_connect(m_webView, "decide-policy", G_CALLBACK(onDecidePolicy), this);
    g_signal_connect(m_webView, "load-changed", G_CALLBACK(onLoadChanged), this);
    g_signal_connect(m_webView, "load-failed", G_CALLBACK(onLoadFailed), this);
    g_signal_connect(m_webView, "create", G_CALLBACK(onCreate), this);
    g_signal_connect(m_webView, "web-process-terminated", G_CALLBACK(onWebProcessTerminated), this);
    g_signal_connect(m_webView, "load-failed-with-tls-errors", G_CALLBACK(onLoadFailedWithTlsErrors), this);
    g_signal_connect(m_webView, "show-option-menu", G_CALLBACK(onShowOptionMenu), this);
    g_signal_connect(m_webView, "script-dialog", G_CALLBACK(onScriptDialog), this);
    g_signal_connect(m_webView, "authenticate", G_CALLBACK(onAuthenticate), this);
    g_signal_connect(m_webView, "run-file-chooser", G_CALLBACK(onRunFileChooser), this);
    g_signal_connect(m_webView, "permission-request", G_CALLBACK(onPermissionRequest), this);
    g_signal_connect(m_webView, "query-permission-state", G_CALLBACK(onQueryPermissionState), this);
    g_signal_connect(m_webView, "show-notification", G_CALLBACK(onShowNotification), this);
    g_signal_connect(m_webView, "context-menu", G_CALLBACK(onContextMenu), this);
    if (auto *engine = BrowserEngine::instance(); engine && engine->networkSession())
        g_signal_connect(engine->networkSession(), "download-started", G_CALLBACK(onDownloadStarted), this);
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
    if (type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION
        || type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        auto *nav = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(nav);
        WebKitURIRequest *request = action ? webkit_navigation_action_get_request(action) : nullptr;
        const char *rawUri = request ? webkit_uri_request_get_uri(request) : nullptr;
        if (rawUri) {
            const QString uri = QString::fromUtf8(rawUri);
            const bool userInitiated = webkit_navigation_action_is_user_gesture(action);
            const auto schemeAction = omaweb::classifyNavigationScheme(uri, userInitiated);
            if (schemeAction != omaweb::NavigationSchemeAction::AllowInWebView) {
                webkit_policy_decision_ignore(decision);
                if (schemeAction == omaweb::NavigationSchemeAction::OpenExternal) {
                    const QUrl url(uri);
                    const QByteArray schemeBytes = url.scheme().toLower().toUtf8();
                    GAppInfo *handler = g_app_info_get_default_for_uri_scheme(schemeBytes.constData());
                    if (handler) {
                        g_object_unref(handler);
                        QDesktopServices::openUrl(url);
                    }
                }
                return TRUE;
            }
        }
        return FALSE;
    }
    if (type != WEBKIT_POLICY_DECISION_TYPE_RESPONSE)
        return FALSE;
    auto *response = WEBKIT_RESPONSE_POLICY_DECISION(decision);
    if (!webkit_response_policy_decision_is_main_frame_main_resource(response))
        return FALSE;
    // What WebKit cannot show is saved instead (the download row).
    if (!webkit_response_policy_decision_is_mime_type_supported(response)) {
        webkit_policy_decision_download(decision);
        return TRUE;
    }
    // Also after redirects: the destination's settings apply before the
    // document parses its subresources.
    const QString host = omaweb::siteHost(QString::fromUtf8(
        webkit_uri_response_get_uri(webkit_response_policy_decision_get_response(response))));
    // The site's desktop or mobile choice. Typed loads, launches and
    // Back/Forward set it before their request (load(), goBack()); a link or
    // a redirect into a site with another choice gets it here, from this
    // document's subresources and scripts on and for every later navigation.
    // The document itself keeps the response that came: asking for it again
    // would send its request twice, and a one-time address (an OAuth
    // redirect's code, an e-mail confirmation or sign-in link) fails the
    // second time. WebKit 2.54 says whether a navigation is the main frame's
    // only here, at the response, when the request has already gone out.
    self->applyUserAgentFor(host);
    self->applyJavaScriptFor(host);
    self->applyFilter(host);
    return FALSE;
}

void WebView::onLoadChanged(WebKitWebView *, WebKitLoadEvent event, WebView *self)
{
    if (event == WEBKIT_LOAD_STARTED) {
        if (std::exchange(self->m_trimmed, false)) {
            self->m_trimmedUri.clear();
            Q_EMIT self->trimmedChanged();
            Q_EMIT self->urlChanged();
        }
        self->setError({});
        self->closePopups();
        // The codecs strip belongs to the page it came up on; an install
        // still running keeps it. A new page after the install gets a new
        // page process for a new site, which finds the codecs anyway.
        if (self->m_codecState != QLatin1String("installing"))
            self->setCodecState({});
    } else if (event == WEBKIT_LOAD_COMMITTED) {
        // A back/forward-cache restore commits without a network response.
        self->applyFilter(self->siteHost());
        self->applyUserAgentFor(self->siteHost());
        Q_EMIT self->javascriptChanged();
        Q_EMIT self->desktopPagesChanged();
    } else if (event == WEBKIT_LOAD_FINISHED && !self->m_ready) {
        self->m_ready = true;
        Q_EMIT self->readyChanged();
    }
}

gboolean WebView::onLoadFailed(WebKitWebView *, WebKitLoadEvent, const char *uri, GError *error, WebView *self)
{
    // Stopped by the person, or turned into a download: no error page.
    if (error && (g_error_matches(error, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED)
            || g_error_matches(error, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)))
        return FALSE;
    const QString failed = QString::fromUtf8(uri);
    self->m_failedUri = failed;
    Q_EMIT self->loadFailed(failed, QString::fromUtf8(error ? error->message : ""));
    // The shell's error page replaces WebKit's own.
    GNetworkMonitor *monitor = g_network_monitor_get_default();
    if (monitor && !g_network_monitor_get_network_available(monitor))
        self->setError(QStringLiteral("offline"), omaweb::siteHost(failed));
    else
        self->setError(QStringLiteral("unreachable"), omaweb::siteHost(failed), loadErrorCode(error));
    return TRUE;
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
        self->m_trimmedUri = self->url();
        self->m_trimmed = true;
        Q_EMIT self->trimmedChanged();
    }
    self->releaseFrameBuffers();
    Q_EMIT self->readyChanged();
    Q_EMIT self->webProcessTerminated();
}

void WebView::applyPageCache()
{
    // A back/forward-cache restore skips the response policy, so a page
    // could come back with the wrong JavaScript setting: no page cache while
    // any site has JavaScript off, nor by default on devices with at most 2 GiB.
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
    updateSurfaceGeometry();
    if (newGeometry.size() != oldGeometry.size())
        updateSize();
}

// WebKit's screen follows the window's: the screen it is on now, and that
// screen's size, scale and refresh rate as they change (a rotation).
void WebView::followScreen()
{
    for (const auto &connection : std::as_const(m_screenConnections))
        disconnect(connection);
    m_screenConnections.clear();
    QScreen *screen = m_window ? m_window->screen() : nullptr;
    if (!screen)
        return;
    auto update = [this] {
        auto *engine = BrowserEngine::instance();
        if (engine && engine->display() && m_window && m_window->screen())
            updateScreen(engine->display(), *m_window->screen());
    };
    m_screenConnections << connect(screen, &QScreen::geometryChanged, this, update)
                        << connect(screen, &QScreen::refreshRateChanged, this, update)
                        << connect(screen, &QScreen::physicalSizeChanged, this, update)
                        << connect(screen, &QScreen::logicalDotsPerInchChanged, this, update)
                        << connect(screen, &QScreen::orientationChanged, this, update);
    update();
}

void WebView::setPageFullscreen(bool full)
{
    if (full != m_pageFullscreen) {
        m_pageFullscreen = full;
        Q_EMIT pageFullscreenChanged();
    }
}

void WebView::exitFullscreen()
{
    if (m_pageFullscreen || (m_window && (m_window->windowStates() & Qt::WindowFullScreen)))
        setFullscreen(false);
}

bool WebView::setFullscreen(bool full)
{
    if (!m_window)
        return false;
    // Fullscreen is added to the window's states and taken off again.
    // Replacing them dropped "maximized" on the way in: Qt asked the
    // compositor to unmaximize, and the window came back unmaximized (in
    // labwc with the title bar it hides only on maximized windows).
    const Qt::WindowStates states = m_window->windowStates();
    if (full) {
        if (!(states & Qt::WindowFullScreen))
            m_beforeFullscreen = states;
        m_window->setWindowStates(states | Qt::WindowFullScreen);
    } else {
        m_window->setWindowStates(m_beforeFullscreen & ~Qt::WindowFullScreen);
    }
    updateFullscreenState();
    return true;
}

// WebKit learns the window's state, whoever changed it, so a page's
// fullscreen ends when the compositor leaves fullscreen.
void WebView::updateFullscreenState()
{
    auto *view = wpeView();
    if (!view || !m_window)
        return;
    auto *top = wpe_view_get_toplevel(view);
    const auto state = wpe_toplevel_get_state(top);
    const bool full = m_window->windowStates() & Qt::WindowFullScreen;
    wpe_toplevel_state_changed(top, static_cast<WPEToplevelState>(
        full ? state | WPE_TOPLEVEL_STATE_FULLSCREEN : state & ~WPE_TOPLEVEL_STATE_FULLSCREEN));
    updateSurfaceGeometry();
}

void WebView::updateSurfaceGeometry()
{
    if (m_subsurface)
        m_subsurface->setGeometry(mapRectToScene(boundingRect()));
}

void WebView::updateSurfaceMapping()
{
    if (m_subsurface)
        m_subsurface->setMapped(m_mapped && opacity() > 0 && m_errorKind.isEmpty() && !m_trimmed);
}

void WebView::setAboveChrome(bool above)
{
    if (m_aboveChrome == above)
        return;
    m_aboveChrome = above;
    if (m_subsurface)
        m_subsurface->setAbove(above);
    Q_EMIT aboveChromeChanged();
}

void WebView::setSubsurfaceActive(bool active)
{
    if (m_subsurfaceActive != active) {
        m_subsurfaceActive = active;
        Q_EMIT subsurfaceActiveChanged();
    }
}

void WebView::updateSize()
{
    if (auto *view = wpeView())
        resizeView(view, qMax(1, qFloor(width())), qMax(1, qFloor(height())));
}

// A browser-wide choice changed. A page that is on screen reloads now; a
// hidden (resident) one when it is shown again, and a trimmed one reloads
// with the new settings anyway when it is restored.
void WebView::reloadForNewSettings()
{
    if (!m_webView || m_trimmed || url().isEmpty() || url() == QLatin1String("about:blank"))
        return;
    if (!m_mapped) {
        m_reloadWhenShown = true;
        return;
    }
    m_reloadWhenShown = false;
    webkit_web_view_reload(m_webView);
}

void WebView::updateMapped()
{
    WPEView *view = wpeView();
    const bool want = view && isVisible() && m_window && m_window->isVisible();
    if (want == m_mapped)
        return;
    m_mapped = want;
    updateSurfaceMapping();
    if (!view)
        return;
    if (want) {
        wpe_view_set_visible(view, TRUE);
        wpe_view_map(view);
        update();
        if (std::exchange(m_reloadWhenShown, false) && !m_trimmed)
            webkit_web_view_reload(m_webView);
    } else {
        wpe_view_unmap(view);
        // Nothing renders while hidden: hand back a frame that was synced
        // but will not be swapped, so WebKit does not wait for it.
        if (m_ackQueued.fetchAndStoreOrdered(0) || m_inFlight) {
            m_unseenFrames = true;
            frameShown();
        }
    }
}

// --- frames -----------------------------------------------------------------

bool WebView::renderBuffer(WPEBuffer *buffer, const WPERectangle *damage, guint nDamage)
{
    if (!m_window)
        return false;
    WPEView *view = wpeView();
    if (m_trimmed) {
        wpe_view_buffer_rendered(view, buffer);
        wpe_view_buffer_released(view, buffer);
        return true;
    }
    if (m_subsurface && WPE_IS_BUFFER_DMA_BUF(buffer)) {
        auto *dma = WPE_BUFFER_DMA_BUF(buffer);
        const auto format = wpe_buffer_dma_buf_get_format(dma);
        const bool opaque = format == formatXRGB8888 || format == formatXBGR8888 || (m_allowOpaque && viewIsOpaque(view));
        // On a failure nothing was submitted or acknowledged: the frame goes
        // the Qt way below, after the subsurface is cleared.
        if (m_subsurface->present(dma, damage, nDamage, opaque) != WaylandSubsurface::Present::Failed) {
            if (m_committed) {
                // Switching from SHM: remove the old Qt node on this transition.
                m_discardFrameNode = true;
                wpe_view_buffer_released(view, m_committed);
                g_clear_object(&m_committed);
                update();
            }
            setSubsurfaceActive(true);
            setRenderPath(QStringLiteral("gpu-dmabuf"));
            return true;
        }
    }
    if (m_subsurfaceActive) {
        m_subsurface->clear();
        setSubsurfaceActive(false);
    }
    // WebKit sends the next frame only after buffer-rendered, so at most
    // one frame waits; should a newer one come anyway, the older is dropped.
    // A dropped frame's damage stays: the newer frame is drawn over what
    // was on screen before the dropped one.
    const bool replacing = m_pending != nullptr;
    if (m_pending) {
        wpe_view_buffer_released(view, m_pending);
        g_object_unref(m_pending);
    }
    m_pending = WPE_BUFFER(g_object_ref(buffer));

    if (BrowserEngine::instance()->mode() != RenderMode::OpenGL) {
        const int bufferWidth = wpe_buffer_get_width(buffer);
        const double scale = width() > 0 ? bufferWidth / width() : 1.0;
        QRegion frameDamage;
        for (guint i = 0; i < nDamage; ++i) {
            const QRectF rect(damage[i].x / scale, damage[i].y / scale, damage[i].width / scale, damage[i].height / scale);
            frameDamage += rect.toAlignedRect();
        }
        // An empty region means "everything", for either frame.
        if (!replacing)
            m_pendingDamage = frameDamage;
        else if (!m_pendingDamage.isEmpty() && !frameDamage.isEmpty())
            m_pendingDamage += frameDamage;
        else
            m_pendingDamage = QRegion();
    }

    if (!m_mapped) {
        // Not on screen: take it as shown right away; the next paint binds
        // and repaints everything.
        m_unseenFrames = true;
        m_inFlight = m_pending;
        m_pending = nullptr;
        frameShown();
        update();
        return true;
    }
    update();
    return true;
}

void WebView::releaseFrameBuffers()
{
    if (m_subsurface) {
        m_subsurface->clear();
        setSubsurfaceActive(false);
    }
    // Detach every slot before notifying WPE. Each slot owns a reference,
    // but the same buffer needs only one release notification.
    WPEBuffer *buffers[] = {std::exchange(m_pending, nullptr), std::exchange(m_inFlight, nullptr),
                            std::exchange(m_committed, nullptr)};
    m_ackQueued.storeRelease(0);
    m_pendingDamage = {};
    m_discardFrameNode = true;
    update();
    auto *view = wpeView();
    for (int i = 0; i < 3; ++i) {
        if (!buffers[i])
            continue;
        if (view && std::find(buffers, buffers + i, buffers[i]) == buffers + i)
            wpe_view_buffer_released(view, buffers[i]);
        g_object_unref(buffers[i]);
    }
    if (m_window && !m_window->isVisible()) {
        const bool persistentScene = m_window->isPersistentSceneGraph();
        const bool persistentGraphics = m_window->isPersistentGraphics();
        m_window->setPersistentSceneGraph(false);
        m_window->setPersistentGraphics(false);
        m_window->releaseResources();
        m_window->setPersistentGraphics(persistentGraphics);
        m_window->setPersistentSceneGraph(persistentScene);
    }
}

void WebView::frameShown()
{
    if (!m_inFlight)
        return;
    WPEView *view = wpeView();
    if (m_committed && m_committed != m_inFlight) {
        if (const int fence = m_releaseFence.fetchAndStoreOrdered(-1); fence >= 0)
            wpe_buffer_set_release_fence(m_committed, fence);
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
    if (std::exchange(m_discardFrameNode, false)) {
        delete oldNode;
        oldNode = nullptr;
    }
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

    // What the image or texture must show. Normally the fresh frame; but
    // frames consumed while the view was not on screen (the first second
    // of a cold start) moved m_committed on without passing here, and the
    // buffer we still point at went back to WebKit, which reuses it. Then
    // the committed one is bound now and everything repainted: drawing from
    // a buffer WebKit is rewriting is what garbled the first page's text.
    // WebKit reuses its buffer objects, so the same object may hold newer
    // pixels: frames it took as shown unseen are counted (m_unseenFrames),
    // and the next fresh frame's damage, relative to one never drawn, does
    // not cover enough either.
    WPEBuffer *source = fresh;
    bool repaintAll = m_unseenFrames;
    if (!source && (!oldNode || shown != m_boundBuffer || m_unseenFrames))
        source = shown;
    m_unseenFrames = false;

    QString path;
    QString problem;
    QSGNode *result = nullptr;
    const QSize bufferSize(wpe_buffer_get_width(shown), wpe_buffer_get_height(shown));

    if (engine->mode() == RenderMode::OpenGL) {
        auto *node = oldNode ? static_cast<FrameNode *>(oldNode) : new FrameNode;
        if (!waitForRenderingFence(shown)) {
            // A failed producer must never be sampled, including on redraw.
            delete node;
            node = nullptr;
            path = QStringLiteral("none");
            problem = QStringLiteral("WebKit rendering fence failed");
        } else if (source && WPE_IS_BUFFER_DMA_BUF(shown)) {
            const quint32 format = wpe_buffer_dma_buf_get_format(WPE_BUFFER_DMA_BUF(shown));
            const bool opaque = format == formatXRGB8888 || format == formatXBGR8888
                || (m_allowOpaque && viewIsOpaque(wpeView()));
            if (node->bindBuffer(shown, m_committed, m_window, bufferSize, opaque, m_cacheTextures, &problem)) {
                path = QStringLiteral("gpu-dmabuf");
            } else {
                // The node would go on sampling the previous frame, whose
                // buffer goes back to WebKit once this frame counts as shown:
                // drop it rather than draw from a buffer being rewritten.
                delete node;
                node = nullptr;
                path = QStringLiteral("none");
            }
        } else if (source && WPE_IS_BUFFER_SHM(shown)) {
            // Mixed: WebKit drew into shared memory, Qt draws with the GPU.
            // The pixels must be uploaded into a texture every frame.
            GBytes *bytes = wpe_buffer_shm_get_data(WPE_BUFFER_SHM(shown));
            gsize size = 0;
            const auto *data = static_cast<const uchar *>(g_bytes_get_data(bytes, &size));
            const QImage image(data, bufferSize.width(), bufferSize.height(), int(wpe_buffer_shm_get_stride(WPE_BUFFER_SHM(shown))),
                               QImage::Format_ARGB32_Premultiplied);
            node->upload(m_window, image);
            path = QStringLiteral("mixed-shm-on-gpu");
            problem = displayDrmProblem(engine->display());
            if (problem.isEmpty())
                problem = QStringLiteral("WebKit sent shared memory although a DRM device was given");
        }
        if (node && node->texture()) {
            const qreal scale = m_window->effectiveDevicePixelRatio();
            const QRectF rect = unstretchedRect(boundingRect(), bufferSize, scale);
            node->setRect(rect);
            node->setSourceRect(frameFitsView(boundingRect(), bufferSize, scale)
                ? QRectF(QPointF(0, 0), QSizeF(bufferSize))
                : QRectF(0, 0, rect.width() * scale, rect.height() * scale));
        } else {
            delete node;
            node = nullptr;
        }
        result = node;
    } else {
        auto *root = oldNode ? static_cast<FrameTiles *>(oldNode) : new FrameTiles;
        if (source && WPE_IS_BUFFER_SHM(source)) {
            // Zero copy: QImage points into WebKit's shared memory.
            GBytes *bytes = wpe_buffer_shm_get_data(WPE_BUFFER_SHM(source));
            gsize size = 0;
            const auto *data = static_cast<const uchar *>(g_bytes_get_data(bytes, &size));
            root->image = QImage(data, bufferSize.width(), bufferSize.height(), int(wpe_buffer_shm_get_stride(WPE_BUFFER_SHM(source))),
                                  QImage::Format_ARGB32_Premultiplied, g_object_unref, g_object_ref(source));
            path = QStringLiteral("software-shm");
        } else if (source) {
            // Mixed: a GPU buffer read back for the software renderer.
            GError *error = nullptr;
            GBytes *pixels = waitForRenderingFence(source, false) ? wpe_buffer_import_to_pixels(source, &error) : nullptr;
            if (pixels) {
                gsize size = 0;
                const auto *data = static_cast<const uchar *>(g_bytes_get_data(pixels, &size));
                root->image = QImage(data, bufferSize.width(), bufferSize.height(), bufferSize.width() * 4,
                                      QImage::Format_ARGB32_Premultiplied, g_object_unref, g_object_ref(shown));
                path = QStringLiteral("mixed-dmabuf-on-software");
                problem = QStringLiteral("WebKit sent a GPU buffer to the software renderer");
            } else {
                path = QStringLiteral("none");
                problem = QString::fromUtf8(error ? error->message : "cannot read the frame");
            }
            g_clear_error(&error);
        }

        const qreal scale = m_window->effectiveDevicePixelRatio();
        const bool fits = frameFitsView(boundingRect(), root->image.size(), scale);
        const QRectF bounds = unstretchedRect(boundingRect(), root->image.size(), scale);
        const int tiles = qMax(1, qCeil(bounds.height() / tileHeight));
        while (root->childCount() < tiles)
            root->appendChildNode(new BufferTileNode);
        while (root->childCount() > tiles) {
            QSGNode *last = root->lastChild();
            root->removeChildNode(last);
            delete last;
        }
        const double sx = !fits ? scale : bounds.width() > 0 ? root->image.width() / bounds.width() : 1.0;
        const double sy = !fits ? scale : bounds.height() > 0 ? root->image.height() / bounds.height() : 1.0;
        int index = 0;
        for (QSGNode *child = root->firstChild(); child; child = child->nextSibling(), ++index) {
            auto *tile = static_cast<BufferTileNode *>(child);
            const double top = index * tileHeight;
            const QRectF target(0, top, bounds.width(), qMin<double>(tileHeight, bounds.height() - top));
            const QRectF sourceRect(0, top * sy, target.width() * sx, target.height() * sy);
            const bool moved = tile->target() != target;
            tile->set(m_window, &root->image, target, sourceRect);
            if (moved || (source && (repaintAll || damage.isEmpty() || damage.intersects(target.toAlignedRect()))))
                tile->markDirty(QSGNode::DirtyMaterial);
        }
        result = root;
    }

    if (source)
        m_boundBuffer = source; // identity only: m_committed/m_inFlight hold the reference
    if (fresh)
        m_ackQueued.storeRelease(1);
    if (!path.isEmpty() && (path != m_lastReportedPath || problem != m_lastReportedProblem)) {
        m_lastReportedPath = path;
        m_lastReportedProblem = problem;
        QMetaObject::invokeMethod(this, [this, path, problem] { setRenderPath(path, problem); }, Qt::QueuedConnection);
    }
    return result;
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
    if (event->button() == Qt::LeftButton)
        showInputPanelForTap();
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
    if (delta.y() != 0)
        Q_EMIT dragged(delta.y() < 0 ? 1 : -1);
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

    // Which way one finger drags (dragged()): 16 pt of travel one way.
    if (event->type() == QEvent::TouchBegin && event->points().size() == 1) {
        m_dragId = event->points().constFirst().id();
        m_dragLastY = event->points().constFirst().position().y();
        m_dragTravel = 0;
    } else if (cancel || event->points().size() != 1) {
        m_dragId = -1;
    } else if (const QEventPoint &point = event->points().constFirst(); point.id() == m_dragId && m_touchIds.contains(m_dragId)) {
        const qreal y = point.position().y();
        const qreal step = m_dragLastY - y; // > 0: the finger moves up
        m_dragLastY = y;
        if ((step > 0) != (m_dragTravel > 0))
            m_dragTravel = 0;
        m_dragTravel += step;
        if (qAbs(m_dragTravel) >= 16) {
            Q_EMIT dragged(m_dragTravel > 0 ? 1 : -1);
            m_dragTravel = 0;
        }
    }

    // A tap: one finger lifted where it went down, before the long press.
    if (event->type() == QEvent::TouchEnd && event->points().size() == 1 && m_longPressTimer.isActive()) {
        const QEventPoint &point = event->points().constFirst();
        if (point.id() == m_longPressId && QLineF(point.position(), m_longPressStart).length() <= 12)
            showInputPanelForTap();
    }

    // One finger held still for half a second: the long-press menu.
    if (event->type() == QEvent::TouchBegin && event->points().size() == 1) {
        m_longPressId = event->points().constFirst().id();
        m_longPressStart = event->points().constFirst().position();
        m_longPressTimer.start();
    } else if (cancel || event->points().size() != 1 || event->type() == QEvent::TouchEnd) {
        m_longPressTimer.stop();
    } else if (m_longPressTimer.isActive()) {
        const QEventPoint &point = event->points().constFirst();
        if (point.id() != m_longPressId || point.state() == QEventPoint::Released
            || QLineF(point.position(), m_longPressStart).length() > 12)
            m_longPressTimer.stop();
    }
    event->accept();
}

void WebView::longPress()
{
    WPEView *view = wpeView();
    if (!view || !m_touchIds.contains(m_longPressId))
        return;
    // WebKit forgets the touch (no tap, no scroll follows), then gets a
    // secondary click where the finger is: its context-menu signal says
    // what is under it (onContextMenu).
    m_touchIds.remove(m_longPressId);
    const QPointF p = m_longPressStart;
    WPEEvent *cancel = wpe_event_touch_new(WPE_EVENT_TOUCH_CANCEL, view, WPE_INPUT_SOURCE_TOUCHSCREEN, 0,
        static_cast<WPEModifiers>(0), guint32(m_longPressId), p.x(), p.y());
    wpe_view_event(view, cancel);
    wpe_event_unref(cancel);
    for (WPEEventType type : {WPE_EVENT_POINTER_DOWN, WPE_EVENT_POINTER_UP}) {
        WPEEvent *click = wpe_event_pointer_button_new(type, view, WPE_INPUT_SOURCE_MOUSE, 0,
            static_cast<WPEModifiers>(0), WPE_BUTTON_SECONDARY, p.x(), p.y(), type == WPE_EVENT_POINTER_DOWN ? 1 : 0);
        wpe_view_event(view, click);
        wpe_event_unref(click);
    }
}

void WebView::touchUngrabEvent()
{
    m_longPressTimer.stop();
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
    // Escape belongs to the browser while a page is fullscreen, so a page
    // that swallows it cannot keep the user in.
    if (m_pageFullscreen && event->key() == Qt::Key_Escape) {
        m_escapeTaken = true;
        exitFullscreen();
        return;
    }
    sendKey(event, true);
}

void WebView::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && std::exchange(m_escapeTaken, false))
        return;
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

// WebKit reports a field's focus only when it changes, so a tap on the field
// that has it already (one the page focused by itself, as a search page does,
// or one whose keyboard the user closed) would never bring the keyboard back.
// Ask for it on every tap while a field has the focus, as a native text field
// does. A tap that moves the focus off the field closes it again through
// imeFocusOut(): WebKit tells no embedder where a tap left the focus.
void WebView::showInputPanelForTap()
{
    if (m_imContext && hasActiveFocus() && !(wpe_input_method_context_get_input_hints(m_imContext) & WPE_INPUT_HINT_INHIBIT_OSK))
        QGuiApplication::inputMethod()->show();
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

// --- pop-ups ----------------------------------------------------------------
//
// WebKit's WPE port draws no dialogs of its own: each request below is kept
// (with a reference) until the designed UI answers it.

QString WebView::displayUrl() const
{
    return displayAddress(url());
}

namespace {

// The host's registrable domain from the public-suffix list (libpsl, which
// WebKit's network stack uses too); without the list, a safe guess.
QString registrableDomain(const QString &host)
{
    if (host.isEmpty() || isIpAddress(host))
        return host;
    static psl_ctx_t *list = psl_latest(nullptr);
    if (!list)
        return fallbackRegistrableDomain(host);
    const QByteArray bytes = host.toUtf8();
    // Points into bytes; null when the host is itself a public suffix.
    const char *domain = psl_registrable_domain(list, bytes.constData());
    return domain ? QString::fromUtf8(domain) : host;
}

} // namespace

QString WebView::addressPrefix() const
{
    return splitDisplayAddress(displayUrl(), registrableDomain(siteHost())).prefix;
}

QString WebView::addressDomain() const
{
    return splitDisplayAddress(displayUrl(), registrableDomain(siteHost())).domain;
}

QString WebView::addressSuffix() const
{
    return splitDisplayAddress(displayUrl(), registrableDomain(siteHost())).suffix;
}

void WebView::setError(const QString &kind, const QString &host, const QString &detail)
{
    if (kind.isEmpty()) {
        g_clear_object(&m_certificate);
        m_failedUri.clear();
    }
    if (kind == m_errorKind && host == m_errorHost && detail == m_errorDetail)
        return;
    m_errorKind = kind;
    m_errorHost = host;
    m_errorDetail = detail;
    Q_EMIT errorChanged();
    Q_EMIT urlChanged();
}

void WebView::closePopups()
{
    if (m_optionMenu) {
        WebKitOptionMenu *menu = std::exchange(m_optionMenu, nullptr);
        g_signal_handlers_disconnect_by_data(menu, this);
        webkit_option_menu_close(menu);
        g_object_unref(menu);
        Q_EMIT optionMenuClosed();
    }
    if (m_scriptDialog) {
        // A page that navigates away leaves its dialog unanswered: cancel.
        webkit_script_dialog_close(m_scriptDialog);
        webkit_script_dialog_unref(std::exchange(m_scriptDialog, nullptr));
        Q_EMIT scriptDialogClosed();
    }
    if (m_authentication) {
        webkit_authentication_request_cancel(m_authentication);
        g_object_unref(std::exchange(m_authentication, nullptr));
        Q_EMIT authenticationClosed();
    }
    if (m_fileChooser) {
        webkit_file_chooser_request_cancel(m_fileChooser);
        g_object_unref(std::exchange(m_fileChooser, nullptr));
        Q_EMIT fileChooserClosed();
    }
    if (m_permission) {
        // Not answered: refused this time, and asked again next time.
        webkit_permission_request_deny(m_permission);
        g_object_unref(std::exchange(m_permission, nullptr));
        Q_EMIT permissionClosed();
    }
}

gboolean WebView::onLoadFailedWithTlsErrors(WebKitWebView *, const char *failingUri, GTlsCertificate *certificate,
    GTlsCertificateFlags errors, WebView *self)
{
    if (self->m_certificate)
        g_object_unref(self->m_certificate);
    self->m_certificate = G_TLS_CERTIFICATE(g_object_ref(certificate));
    self->m_certificateUri = QString::fromUtf8(failingUri);
    self->m_failedUri = self->m_certificateUri;
    // Set after the certificate: setError clears it only for "no error".
    self->m_errorKind.clear();
    self->setError(QStringLiteral("certificate"), omaweb::siteHost(self->m_certificateUri), certificateErrorCode(unsigned(errors)));
    return TRUE;
}

void WebView::continueAnyway()
{
    auto *engine = BrowserEngine::instance();
    if (!m_webView || !engine || !m_certificate || m_errorKind != QLatin1String("certificate"))
        return;
    const QUrl target(m_certificateUri);
    webkit_network_session_allow_tls_certificate_for_host(engine->networkSession(), m_certificate,
        target.host(QUrl::FullyEncoded).toUtf8().constData());
    const QString uri = m_certificateUri;
    setError({});
    load(uri);
}

void WebView::leaveErrorPage()
{
    setError({});
    if (canGoBack())
        goBack();
    else if (m_webView)
        load(QStringLiteral("about:blank"));
}

// <select>: WebKit asks for its list as a menu. (A <select multiple> is
// drawn inside the page as a list box by WebKit and never asks.)
gboolean WebView::onShowOptionMenu(WebKitWebView *, WebKitOptionMenu *menu, WebKitRectangle *, WebView *self)
{
    if (self->m_optionMenu) {
        g_signal_handlers_disconnect_by_data(self->m_optionMenu, self);
        g_object_unref(self->m_optionMenu);
    }
    self->m_optionMenu = WEBKIT_OPTION_MENU(g_object_ref(menu));
    g_signal_connect_swapped(menu, "close", G_CALLBACK(+[](WebView *view) {
        if (!view->m_optionMenu)
            return;
        g_signal_handlers_disconnect_by_data(view->m_optionMenu, view);
        g_object_unref(std::exchange(view->m_optionMenu, nullptr));
        Q_EMIT view->optionMenuClosed();
    }), self);
    QVariantList items;
    const guint count = webkit_option_menu_get_n_items(menu);
    for (guint i = 0; i < count; ++i) {
        WebKitOptionMenuItem *item = webkit_option_menu_get_item(menu, i);
        items.append(QVariantMap{
            {QStringLiteral("label"), QString::fromUtf8(webkit_option_menu_item_get_label(item))},
            {QStringLiteral("enabled"), bool(webkit_option_menu_item_is_enabled(item))},
            {QStringLiteral("selected"), bool(webkit_option_menu_item_is_selected(item))},
            {QStringLiteral("group"), bool(webkit_option_menu_item_is_group_label(item))},
        });
    }
    Q_EMIT self->optionMenuRequested(items);
    return TRUE;
}

void WebView::chooseOption(int index)
{
    if (!m_optionMenu)
        return;
    if (index >= 0 && guint(index) < webkit_option_menu_get_n_items(m_optionMenu))
        webkit_option_menu_activate_item(m_optionMenu, guint(index));
    closeOptionMenu();
}

void WebView::closeOptionMenu()
{
    if (!m_optionMenu)
        return;
    WebKitOptionMenu *menu = std::exchange(m_optionMenu, nullptr);
    g_signal_handlers_disconnect_by_data(menu, this);
    webkit_option_menu_close(menu);
    g_object_unref(menu);
    Q_EMIT optionMenuClosed();
}

// alert(), confirm(), prompt() and "leave this page?".
gboolean WebView::onScriptDialog(WebKitWebView *, WebKitScriptDialog *dialog, WebView *self)
{
    if (self->m_scriptDialog) {
        webkit_script_dialog_close(dialog); // one at a time
        return TRUE;
    }
    self->m_scriptDialog = webkit_script_dialog_ref(dialog);
    QString kind;
    switch (webkit_script_dialog_get_dialog_type(dialog)) {
    case WEBKIT_SCRIPT_DIALOG_ALERT: kind = QStringLiteral("alert"); break;
    case WEBKIT_SCRIPT_DIALOG_CONFIRM: kind = QStringLiteral("confirm"); break;
    case WEBKIT_SCRIPT_DIALOG_PROMPT: kind = QStringLiteral("prompt"); break;
    case WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM: kind = QStringLiteral("leave"); break;
    }
    const QString defaultText = kind == QLatin1String("prompt")
        ? QString::fromUtf8(webkit_script_dialog_prompt_get_default_text(dialog)) : QString();
    Q_EMIT self->scriptDialogRequested(kind, self->siteHost(), QString::fromUtf8(webkit_script_dialog_get_message(dialog)), defaultText);
    return TRUE;
}

void WebView::answerScriptDialog(bool accepted, const QString &text)
{
    if (!m_scriptDialog)
        return;
    WebKitScriptDialog *dialog = std::exchange(m_scriptDialog, nullptr);
    switch (webkit_script_dialog_get_dialog_type(dialog)) {
    case WEBKIT_SCRIPT_DIALOG_CONFIRM:
    case WEBKIT_SCRIPT_DIALOG_BEFORE_UNLOAD_CONFIRM:
        webkit_script_dialog_confirm_set_confirmed(dialog, accepted);
        break;
    case WEBKIT_SCRIPT_DIALOG_PROMPT:
        // Cancel answers null: the text is set only when accepted.
        if (accepted)
            webkit_script_dialog_prompt_set_text(dialog, text.toUtf8().constData());
        break;
    default:
        break;
    }
    webkit_script_dialog_close(dialog);
    webkit_script_dialog_unref(dialog);
    Q_EMIT scriptDialogClosed();
}

// HTTP sign-in (Basic, Digest and the like). Certificate and PIN requests
// are left to WebKit, which refuses them.
gboolean WebView::onAuthenticate(WebKitWebView *, WebKitAuthenticationRequest *request, WebView *self)
{
    switch (webkit_authentication_request_get_scheme(request)) {
    case WEBKIT_AUTHENTICATION_SCHEME_CLIENT_CERTIFICATE_REQUESTED:
    case WEBKIT_AUTHENTICATION_SCHEME_CLIENT_CERTIFICATE_PIN_REQUESTED:
    case WEBKIT_AUTHENTICATION_SCHEME_SERVER_TRUST_EVALUATION_REQUESTED:
        return FALSE;
    default:
        break;
    }
    if (self->m_authentication) {
        webkit_authentication_request_cancel(self->m_authentication);
        g_object_unref(self->m_authentication);
    }
    self->m_authentication = WEBKIT_AUTHENTICATION_REQUEST(g_object_ref(request));
    Q_EMIT self->authenticationRequested(QString::fromUtf8(webkit_authentication_request_get_host(request)),
        QString::fromUtf8(webkit_authentication_request_get_realm(request)),
        webkit_authentication_request_is_retry(request));
    return TRUE;
}

void WebView::authenticate(const QString &user, const QString &password)
{
    if (!m_authentication)
        return;
    WebKitAuthenticationRequest *request = std::exchange(m_authentication, nullptr);
    // Kept until Omaweb quits, never on disk.
    WebKitCredential *credential = webkit_credential_new(user.toUtf8().constData(), password.toUtf8().constData(),
        WEBKIT_CREDENTIAL_PERSISTENCE_FOR_SESSION);
    webkit_authentication_request_authenticate(request, credential);
    webkit_credential_free(credential);
    g_object_unref(request);
    Q_EMIT authenticationClosed();
}

void WebView::cancelAuthentication()
{
    if (!m_authentication)
        return;
    WebKitAuthenticationRequest *request = std::exchange(m_authentication, nullptr);
    webkit_authentication_request_cancel(request);
    g_object_unref(request);
    Q_EMIT authenticationClosed();
}

// <input type="file">.
gboolean WebView::onRunFileChooser(WebKitWebView *, WebKitFileChooserRequest *request, WebView *self)
{
    if (self->m_fileChooser) {
        webkit_file_chooser_request_cancel(self->m_fileChooser);
        g_object_unref(self->m_fileChooser);
    }
    self->m_fileChooser = WEBKIT_FILE_CHOOSER_REQUEST(g_object_ref(request));
    QStringList accept;
    if (const gchar *const *types = webkit_file_chooser_request_get_mime_types(request)) {
        for (; *types; ++types)
            accept.append(QString::fromUtf8(*types));
    }
    QVariantList recent;
    const QString home = QDir::homePath();
    for (const RecentFile &file : readRecentFiles(recentFilesPath(), accept)) {
        const QFileInfo info(file.path);
        QString folder = info.absolutePath();
        if (folder == home || folder.startsWith(home + QLatin1Char('/')))
            folder = QLatin1Char('~') + folder.mid(home.size());
        recent.append(QVariantMap{
            {QStringLiteral("path"), file.path},
            {QStringLiteral("name"), info.fileName()},
            {QStringLiteral("folder"), folder},
            {QStringLiteral("mimeType"), file.mimeType},
        });
    }
    Q_EMIT self->fileChooserRequested(accept, webkit_file_chooser_request_get_select_multiple(request), recent);
    return TRUE;
}

void WebView::chooseFiles(const QStringList &paths)
{
    if (!m_fileChooser)
        return;
    WebKitFileChooserRequest *request = std::exchange(m_fileChooser, nullptr);
    if (paths.isEmpty()) {
        webkit_file_chooser_request_cancel(request);
    } else {
        QList<QByteArray> bytes;
        QList<const gchar *> list;
        for (const QString &path : paths)
            bytes.append(QFile::encodeName(path));
        for (const QByteArray &b : std::as_const(bytes))
            list.append(b.constData());
        list.append(nullptr);
        webkit_file_chooser_request_select_files(request, list.constData());
    }
    g_object_unref(request);
    Q_EMIT fileChooserClosed();
}

bool WebView::accepts(const QStringList &accept, const QString &path) const
{
    return acceptsFile(accept, mimeTypeOf(path), QFileInfo(path).fileName());
}

QString WebView::mimeTypeOf(const QString &path) const
{
    return QMimeDatabase().mimeTypeForFile(path).name();
}

void WebView::cancelFileChooser()
{
    chooseFiles({});
}

// Location, notifications, camera and microphone: asked once per site, the
// answer kept (SitePermissions). Everything else a page may ask for is
// refused without asking.
namespace {

QString permissionKind(WebKitPermissionRequest *request)
{
    if (WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(request))
        return QStringLiteral("location");
    if (WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(request))
        return QStringLiteral("notifications");
    if (WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(request)) {
        auto *media = WEBKIT_USER_MEDIA_PERMISSION_REQUEST(request);
        if (webkit_user_media_permission_is_for_display_device(media))
            return {};
        const bool audio = webkit_user_media_permission_is_for_audio_device(media);
        const bool video = webkit_user_media_permission_is_for_video_device(media);
        if (audio && video)
            return QStringLiteral("camera-microphone");
        if (video)
            return QStringLiteral("camera");
        if (audio)
            return QStringLiteral("microphone");
    }
    return {};
}

// The Permissions API's names (navigator.permissions.query).
QString permissionKindForQuery(const QString &name)
{
    if (name == QLatin1String("geolocation"))
        return QStringLiteral("location");
    if (name == QLatin1String("notifications") || name == QLatin1String("camera") || name == QLatin1String("microphone"))
        return name;
    return {};
}

} // namespace

gboolean WebView::onPermissionRequest(WebKitWebView *, WebKitPermissionRequest *request, WebView *self)
{
    auto *engine = BrowserEngine::instance();
    const QString kind = permissionKind(request);
    const QString host = self->siteHost();
    if (!engine || kind.isEmpty() || host.isEmpty() || self->m_permission) {
        webkit_permission_request_deny(request);
        return TRUE;
    }
    engine->permissions().reload();
    switch (engine->permissions().answer(host, kind)) {
    case SitePermissions::Answer::Allow:
        webkit_permission_request_allow(request);
        return TRUE;
    case SitePermissions::Answer::Deny:
        webkit_permission_request_deny(request);
        return TRUE;
    case SitePermissions::Answer::Ask:
        break;
    }
    self->m_permission = WEBKIT_PERMISSION_REQUEST(g_object_ref(request));
    self->m_permissionKind = kind;
    self->m_permissionHost = host;
    Q_EMIT self->permissionRequested(kind, host);
    return TRUE;
}

void WebView::answerPermission(bool allow)
{
    if (!m_permission)
        return;
    WebKitPermissionRequest *request = std::exchange(m_permission, nullptr);
    allow ? webkit_permission_request_allow(request) : webkit_permission_request_deny(request);
    g_object_unref(request);
    if (auto *engine = BrowserEngine::instance()) {
        QString error;
        if (!engine->permissions().remember(m_permissionHost, m_permissionKind, allow, &error))
            qWarning("omaweb: saving the answer for %s: %s", qPrintable(m_permissionHost), qPrintable(error));
    }
    Q_EMIT permissionClosed();
}

gboolean WebView::onQueryPermissionState(WebKitWebView *, WebKitPermissionStateQuery *query, WebView *)
{
    auto *engine = BrowserEngine::instance();
    const QString kind = permissionKindForQuery(QString::fromUtf8(webkit_permission_state_query_get_name(query)));
    WebKitSecurityOrigin *origin = webkit_permission_state_query_get_security_origin(query);
    if (!engine || kind.isEmpty() || !origin)
        return FALSE;
    engine->permissions().reload();
    WebKitPermissionState state = WEBKIT_PERMISSION_STATE_PROMPT;
    switch (engine->permissions().answer(QString::fromUtf8(webkit_security_origin_get_host(origin)), kind)) {
    case SitePermissions::Answer::Allow: state = WEBKIT_PERMISSION_STATE_GRANTED; break;
    case SitePermissions::Answer::Deny: state = WEBKIT_PERMISSION_STATE_DENIED; break;
    case SitePermissions::Answer::Ask: break;
    }
    webkit_permission_state_query_finish(query, state);
    return TRUE;
}

// A site allowed to notify: its notifications go to the shell's notification
// centre (org.freedesktop.Notifications).
gboolean WebView::onShowNotification(WebKitWebView *, WebKitNotification *notification, WebView *self)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.Notifications"),
        QStringLiteral("/org/freedesktop/Notifications"), QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
    QString title = QString::fromUtf8(webkit_notification_get_title(notification));
    if (title.isEmpty())
        title = self->siteHost();
    message << QStringLiteral("Omaweb") << quint32(0) << QStringLiteral("omarchy-browser") << title
            << QString::fromUtf8(webkit_notification_get_body(notification)) << QStringList() << QVariantMap() << qint32(-1);
    QDBusConnection::sessionBus().send(message); // no answer needed
    return TRUE;
}

// Long press (longPress() sends WebKit a secondary click): links and images
// get the designed menu; WPE has no menu of its own to show.
gboolean WebView::onContextMenu(WebKitWebView *, WebKitContextMenu *, WebKitHitTestResult *hit, WebView *self)
{
    const QString link = webkit_hit_test_result_context_is_link(hit)
        ? QString::fromUtf8(webkit_hit_test_result_get_link_uri(hit)) : QString();
    if (webkit_hit_test_result_context_is_image(hit))
        Q_EMIT self->imageMenuRequested(QString::fromUtf8(webkit_hit_test_result_get_image_uri(hit)), link);
    else if (!link.isEmpty())
        Q_EMIT self->linkMenuRequested(link);
    return TRUE;
}

void WebView::copyText(const QString &text)
{
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

void WebView::copyImage(const QString &uri)
{
    auto *engine = BrowserEngine::instance();
    if (!engine || !engine->networkSession() || uri.isEmpty())
        return;
    // Fetched with the page's cookies into a temporary file, then put on the
    // clipboard as an image; it never shows as a download.
    WebKitDownload *download = webkit_network_session_download_uri(engine->networkSession(), uri.toUtf8().constData());
    auto *directory = new QTemporaryDir;
    g_object_set_data_full(G_OBJECT(download), "omaweb-clipboard", directory, [](gpointer d) { delete static_cast<QTemporaryDir *>(d); });
    g_signal_connect(download, "decide-destination", G_CALLBACK(+[](WebKitDownload *d, const char *, gpointer) -> gboolean {
        auto *dir = static_cast<QTemporaryDir *>(g_object_get_data(G_OBJECT(d), "omaweb-clipboard"));
        webkit_download_set_destination(d, QFile::encodeName(dir->filePath(QStringLiteral("image"))).constData());
        return TRUE;
    }), nullptr);
    g_signal_connect(download, "finished", G_CALLBACK(+[](WebKitDownload *d, gpointer) {
        // The 2.0 API's destinations are file paths, not URIs.
        const char *destination = webkit_download_get_destination(d);
        const QImage image(destination ? QFile::decodeName(destination) : QString());
        if (!image.isNull())
            if (QClipboard *clipboard = QGuiApplication::clipboard())
                clipboard->setImage(image);
        g_object_unref(d);
    }), nullptr);
}

void WebView::saveUri(const QString &uri)
{
    auto *engine = BrowserEngine::instance();
    if (!engine || !engine->networkSession() || uri.isEmpty())
        return;
    trackDownload(webkit_network_session_download_uri(engine->networkSession(), uri.toUtf8().constData()));
}

// --- downloads --------------------------------------------------------------

void WebView::onDownloadStarted(WebKitNetworkSession *, WebKitDownload *download, WebView *self)
{
    // Every view hears every download of the session: only this view's
    // pages' downloads, and not those saveUri/copyImage already handle.
    if (webkit_download_get_web_view(download) != self->m_webView || download == self->m_download
        || g_object_get_data(G_OBJECT(download), "omaweb-clipboard"))
        return;
    self->trackDownload(WEBKIT_DOWNLOAD(g_object_ref(download)));
}

void WebView::trackDownload(WebKitDownload *download)
{
    // Takes the reference it is given.
    releaseDownload();
    m_download = download;
    m_downloadState = QStringLiteral("running");
    m_downloadFailed = false;
    m_downloadReceived = 0;
    m_downloadTotal = 0;
    m_downloadPath.clear();
    m_downloadMime.clear();
    WebKitURIRequest *request = webkit_download_get_request(download);
    m_downloadUri = request ? QString::fromUtf8(webkit_uri_request_get_uri(request)) : QString();
    m_downloadSuggested = QUrl(m_downloadUri).fileName();

    g_signal_connect(download, "decide-destination", G_CALLBACK(+[](WebKitDownload *d, const char *suggested, WebView *self) -> gboolean {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
        if (dir.isEmpty())
            dir = QDir::homePath() + QLatin1String("/Downloads");
        QDir().mkpath(dir);
        self->m_downloadSuggested = QString::fromUtf8(suggested);
        self->m_downloadPath = downloadPath(dir, self->m_downloadSuggested);
        if (WebKitURIResponse *response = webkit_download_get_response(d))
            self->m_downloadMime = QString::fromUtf8(webkit_uri_response_get_mime_type(response));
        if (self->m_downloadMime.isEmpty())
            self->m_downloadMime = QMimeDatabase().mimeTypeForFile(self->m_downloadPath, QMimeDatabase::MatchExtension).name();
        webkit_download_set_destination(d, QFile::encodeName(self->m_downloadPath).constData());
        Q_EMIT self->downloadChanged();
        return TRUE;
    }), this);
    g_signal_connect(download, "received-data", G_CALLBACK(+[](WebKitDownload *d, guint64, WebView *self) {
        self->m_downloadReceived = double(webkit_download_get_received_data_length(d));
        if (WebKitURIResponse *response = webkit_download_get_response(d))
            self->m_downloadTotal = double(webkit_uri_response_get_content_length(response));
        Q_EMIT self->downloadChanged();
    }), this);
    g_signal_connect(download, "failed", G_CALLBACK(+[](WebKitDownload *, GError *error, WebView *self) {
        self->m_downloadFailed = true;
        if (error)
            qWarning("omaweb: download of %s failed: %s", qPrintable(self->m_downloadUri), error->message);
    }), this);
    g_signal_connect(download, "finished", G_CALLBACK(+[](WebKitDownload *, WebView *self) {
        // WebKit sends "finished" after "failed" too.
        self->m_downloadState = self->m_downloadFailed ? QStringLiteral("failed") : QStringLiteral("finished");
        if (!self->m_downloadFailed && self->m_downloadTotal <= 0)
            self->m_downloadTotal = self->m_downloadReceived;
        Q_EMIT self->downloadChanged();
    }), this);
    Q_EMIT downloadChanged();
}

void WebView::releaseDownload()
{
    if (!m_download)
        return;
    g_signal_handlers_disconnect_by_data(m_download, this);
    if (m_downloadState == QLatin1String("running"))
        webkit_download_cancel(m_download);
    g_object_unref(std::exchange(m_download, nullptr));
}

QString WebView::downloadName() const
{
    if (!m_downloadPath.isEmpty())
        return QFileInfo(m_downloadPath).fileName();
    return m_downloadSuggested;
}

double WebView::downloadProgress() const
{
    if (m_downloadState == QLatin1String("finished"))
        return 1.0;
    return m_downloadTotal > 0 ? qBound(0.0, m_downloadReceived / m_downloadTotal, 1.0) : 0.0;
}

void WebView::cancelDownload()
{
    if (!m_download || m_downloadState != QLatin1String("running"))
        return;
    g_signal_handlers_disconnect_by_data(m_download, this);
    webkit_download_cancel(m_download);
    g_object_unref(std::exchange(m_download, nullptr));
    m_downloadState.clear();
    Q_EMIT downloadChanged();
}

void WebView::retryDownload()
{
    const QString uri = m_downloadUri;
    if (!uri.isEmpty())
        saveUri(uri);
}

void WebView::openDownload()
{
    if (m_downloadState == QLatin1String("finished") && !m_downloadPath.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_downloadPath));
    dismissDownload();
}

void WebView::dismissDownload()
{
    if (m_downloadState == QLatin1String("running"))
        return;
    releaseDownload();
    m_downloadState.clear();
    Q_EMIT downloadChanged();
}

} // namespace omaweb
