#include "wpeplatform.h"
#include "waylandsubsurface.h"
#include "wpeclipboard.h"

#include "../core/devbuild.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <libdrm/drm_fourcc.h>

#include <QDeadlineTimer>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QByteArray>
#include <QList>
#include <QGuiApplication>
#include <QScreen>
#include <QStringView>

#include <chrono>
#include <condition_variable>
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#ifndef EGL_DRM_RENDER_NODE_FILE_EXT
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#endif

using omaweb::RenderMode;
using omaweb::ViewSink;

// WPE's DisplayLink invokes its clients on a secondary thread. A frame
// callback supplies the phase. While an active observer has no outstanding
// frame (e.g. rAF on a static page), keep ticking at the screen's rate.
class ScreenClock {
public:
    ScreenClock(WPEScreenSyncObserver *observer, int milliHz)
        : observer(observer), period(1000000000000LL / milliHz), worker([this] { run(); }) {}

    ~ScreenClock() { stop(); }

    void stop()
    {
        if (!worker.joinable())
            return;
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        changed.notify_one();
        worker.join();
    }

    void setActive(bool value)
    {
        std::lock_guard lock(mutex);
        active = value;
        tick = false;
        deadline = Clock::now() + period;
        changed.notify_one();
    }

    void setVisible(bool value)
    {
        std::lock_guard lock(mutex);
        if (visible == value)
            return;
        visible = value;
        tick = false;
        lastFrame.reset();
        deadline = Clock::now() + period;
        changed.notify_one();
    }

    void setPeriod(int milliHz)
    {
        std::lock_guard lock(mutex);
        period = std::chrono::nanoseconds(1000000000000LL / milliHz);
        changed.notify_one();
    }

    // Each view's frame callback is tracked on its own. A view whose
    // callback stalls (a hidden or occluded surface the compositor stops
    // painting) holds the clock back for four periods at most, never the
    // other views for good.
    void requested(const void *view)
    {
        std::lock_guard lock(mutex);
        pending[view] = Clock::now();
        if (active)
            changed.notify_one();
    }

    void finished(const void *view, std::optional<uint32_t> timestamp)
    {
        std::lock_guard lock(mutex);
        pending.erase(view);
        if (!active)
            return;
        if (timestamp && timestamp != lastFrame) {
            lastFrame = timestamp;
            tick = true;
        }
        deadline = Clock::now() + period;
        changed.notify_one();
    }

private:
    using Clock = std::chrono::steady_clock;
    void run()
    {
        std::unique_lock lock(mutex);
        while (!stopping) {
            if (!active || !visible) {
                changed.wait(lock);
                continue;
            }
            if (!pending.empty() && !tick) {
                auto oldest = Clock::time_point::max();
                for (const auto &entry : pending)
                    oldest = std::min(oldest, entry.second);
                if (Clock::now() < oldest + 4 * period) {
                    changed.wait_until(lock, oldest + 4 * period);
                    continue;
                }
                pending.clear(); // stalled callbacks: tick at the screen's rate
            }
            if (!tick && Clock::now() < deadline) {
                changed.wait_until(lock, deadline);
                continue;
            }
            tick = false;
            deadline = Clock::now() + period;
            lock.unlock();
            WPE_SCREEN_SYNC_OBSERVER_GET_CLASS(observer)->sync(observer);
            lock.lock();
        }
    }

    WPEScreenSyncObserver *observer;
    std::chrono::nanoseconds period;
    std::mutex mutex;
    std::condition_variable changed;
    Clock::time_point deadline;
    std::optional<uint32_t> lastFrame;
    std::map<const void *, Clock::time_point> pending;
    bool stopping = false;
    bool active = false;
    bool visible = true;
    bool tick = false;
    std::thread worker;
};

struct OmawebScreenSyncObserver {
    WPEScreenSyncObserver parent_instance;
    ScreenClock *clock;
};
struct OmawebScreenSyncObserverClass { WPEScreenSyncObserverClass parent_class; };
G_DEFINE_TYPE(OmawebScreenSyncObserver, omaweb_screen_sync_observer, WPE_TYPE_SCREEN_SYNC_OBSERVER)
static void omaweb_screen_sync_observer_init(OmawebScreenSyncObserver *) {}
static void omaweb_screen_sync_observer_class_init(OmawebScreenSyncObserverClass *klass)
{
    WPE_SCREEN_SYNC_OBSERVER_CLASS(klass)->start = [](WPEScreenSyncObserver *observer) {
        reinterpret_cast<OmawebScreenSyncObserver *>(observer)->clock->setActive(true);
    };
    WPE_SCREEN_SYNC_OBSERVER_CLASS(klass)->stop = [](WPEScreenSyncObserver *observer) {
        reinterpret_cast<OmawebScreenSyncObserver *>(observer)->clock->setActive(false);
    };
    G_OBJECT_CLASS(klass)->finalize = [](GObject *object) {
        delete reinterpret_cast<OmawebScreenSyncObserver *>(object)->clock;
        G_OBJECT_CLASS(omaweb_screen_sync_observer_parent_class)->finalize(object);
    };
}

struct OmawebScreen {
    WPEScreen parent_instance;
    OmawebScreenSyncObserver *observer;
};
struct OmawebScreenClass { WPEScreenClass parent_class; };
G_DEFINE_TYPE(OmawebScreen, omaweb_screen, WPE_TYPE_SCREEN)
static void omaweb_screen_init(OmawebScreen *) {}
static void omaweb_screen_class_init(OmawebScreenClass *klass)
{
    WPE_SCREEN_CLASS(klass)->get_sync_observer = [](WPEScreen *screen) {
        return WPE_SCREEN_SYNC_OBSERVER(reinterpret_cast<OmawebScreen *>(screen)->observer);
    };
    G_OBJECT_CLASS(klass)->finalize = [](GObject *object) {
        g_clear_object(&reinterpret_cast<OmawebScreen *>(object)->observer);
        G_OBJECT_CLASS(omaweb_screen_parent_class)->finalize(object);
    };
}

static int milliHzOf(const QScreen &output)
{
    return output.refreshRate() >= 1 ? qRound(output.refreshRate() * 1000) : 60000;
}

static void describeScreen(OmawebScreen *screen, const QScreen &output)
{
    auto *wpe = WPE_SCREEN(screen);
    wpe_screen_set_refresh_rate(wpe, milliHzOf(output));
    wpe_screen_set_size(wpe, output.size().width(), output.size().height());
    wpe_screen_set_scale(wpe, output.devicePixelRatio());
    wpe_screen_set_physical_size(wpe, qRound(output.physicalSize().width()), qRound(output.physicalSize().height()));
}

static OmawebScreen *createScreen(const QScreen &output)
{
    auto *screen = reinterpret_cast<OmawebScreen *>(g_object_new(omaweb_screen_get_type(), "id", 1u, nullptr));
    screen->observer = reinterpret_cast<OmawebScreenSyncObserver *>(g_object_new(omaweb_screen_sync_observer_get_type(), nullptr));
    screen->observer->clock = new ScreenClock(WPE_SCREEN_SYNC_OBSERVER(screen->observer), milliHzOf(output));
    describeScreen(screen, output);
    return screen;
}

// ---------------------------------------------------------------------------
// OmawebDisplay
// ---------------------------------------------------------------------------

struct OmawebDisplay {
    WPEDisplay parent_instance;
    RenderMode mode;
    WPEDRMDevice *drmDevice;
    char *drmProblem;
    WPEBufferFormats *formats;
    gboolean explicitSync;
    OmawebScreen *screen;
    WPEBufferFormats *opaqueFormats;
    WPEClipboard *clipboard;
};
struct OmawebDisplayClass {
    WPEDisplayClass parent_class;
};
static GType omaweb_display_get_type();
G_DEFINE_TYPE(OmawebDisplay, omaweb_display, WPE_TYPE_DISPLAY)
#define OMAWEB_DISPLAY(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), omaweb_display_get_type(), OmawebDisplay))
#define OMAWEB_IS_DISPLAY(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), omaweb_display_get_type()))

// ---------------------------------------------------------------------------
// OmawebToplevel: one per view; its size and scale are the Qt item's.
// ---------------------------------------------------------------------------

struct OmawebToplevel {
    WPEToplevel parent_instance;
    bool opaque;
};
struct OmawebToplevelClass {
    WPEToplevelClass parent_class;
};
static GType omaweb_toplevel_get_type();
G_DEFINE_TYPE(OmawebToplevel, omaweb_toplevel, WPE_TYPE_TOPLEVEL)

// ---------------------------------------------------------------------------
// OmawebView
// ---------------------------------------------------------------------------

struct OmawebView {
    WPEView parent_instance;
    ViewSink *sink;
    WPERectangle opaqueRect;
};
struct OmawebViewClass {
    WPEViewClass parent_class;
};
static GType omaweb_view_get_type();
G_DEFINE_TYPE(OmawebView, omaweb_view, WPE_TYPE_VIEW)
#define OMAWEB_VIEW(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), omaweb_view_get_type(), OmawebView))
#define OMAWEB_IS_VIEW(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), omaweb_view_get_type()))

// ---------------------------------------------------------------------------
// OmawebIMContext: WebKit's input-method requests for one view, answered
// by Qt's input method (QInputMethod: the on-screen keyboard, or the
// compositor's text-input protocol).
// ---------------------------------------------------------------------------

struct OmawebIMContext {
    WPEInputMethodContext parent_instance;
    QByteArray *preedit; // UTF-8
    int preeditCursor;   // characters
};
struct OmawebIMContextClass {
    WPEInputMethodContextClass parent_class;
};
static GType omaweb_im_context_get_type();
G_DEFINE_TYPE(OmawebIMContext, omaweb_im_context, WPE_TYPE_INPUT_METHOD_CONTEXT)
#define OMAWEB_IM_CONTEXT(obj) (G_TYPE_CHECK_INSTANCE_CAST((obj), omaweb_im_context_get_type(), OmawebIMContext))
#define OMAWEB_IS_IM_CONTEXT(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), omaweb_im_context_get_type()))

static ViewSink *sinkForContext(WPEInputMethodContext *context)
{
    WPEView *view = wpe_input_method_context_get_view(context);
    return view && OMAWEB_IS_VIEW(view) ? OMAWEB_VIEW(view)->sink : nullptr;
}

// --- display ---------------------------------------------------------------

static bool lookUpDrmDevice(OmawebDisplay *self, EGLDisplay eglDisplay)
{
    auto fail = [self](const char *why) {
        g_free(self->drmProblem);
        self->drmProblem = g_strdup(why);
        return false;
    };
    const char *clientExtensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!clientExtensions || !strstr(clientExtensions, "EGL_EXT_device_query"))
        return fail("EGL_EXT_device_query is not available");

    auto queryDisplayAttrib = reinterpret_cast<PFNEGLQUERYDISPLAYATTRIBEXTPROC>(eglGetProcAddress("eglQueryDisplayAttribEXT"));
    auto queryDeviceString = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC>(eglGetProcAddress("eglQueryDeviceStringEXT"));
    if (!queryDisplayAttrib || !queryDeviceString)
        return fail("EGL device query functions are missing");

    EGLAttrib device = 0;
    if (!queryDisplayAttrib(eglDisplay, EGL_DEVICE_EXT, &device) || !device)
        return fail("Qt's EGL display has no EGL device");
    auto eglDevice = reinterpret_cast<EGLDeviceEXT>(device);

    const char *deviceExtensions = queryDeviceString(eglDevice, EGL_EXTENSIONS);
    if (!deviceExtensions || !strstr(deviceExtensions, "EGL_EXT_device_drm"))
        return fail("the EGL device is not a DRM device (EGL_EXT_device_drm)");
    const char *primary = queryDeviceString(eglDevice, EGL_DRM_DEVICE_FILE_EXT);
    const char *render = strstr(deviceExtensions, "EGL_EXT_device_drm_render_node")
        ? queryDeviceString(eglDevice, EGL_DRM_RENDER_NODE_FILE_EXT)
        : nullptr;
    if (!render)
        return fail("the EGL device has no DRM render node (EGL_EXT_device_drm_render_node)");

    self->drmDevice = wpe_drm_device_new(primary, render);
    return self->drmDevice != nullptr;
}

// WPEDisplay 2.54 caches a successful get_egl_display and terminates it
// in dispose. QtWayland owns this display across window/context recreation.
// Give WPE the same rendering formats and modifiers directly instead.
static WPEBufferFormats *eglFormats(EGLDisplay display, WPEDRMDevice *device)
{
    const auto extensions = QByteArray(eglQueryString(display, EGL_EXTENSIONS)).split(' ');
    if (!extensions.contains("EGL_EXT_image_dma_buf_import_modifiers"))
        return nullptr;
    const auto formats = reinterpret_cast<PFNEGLQUERYDMABUFFORMATSEXTPROC>(eglGetProcAddress("eglQueryDmaBufFormatsEXT"));
    const auto modifiers = reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    EGLint count = 0;
    if (!formats || !formats(display, 0, nullptr, &count) || count <= 0)
        return nullptr;
    QList<EGLint> codes(count);
    if (!formats(display, count, codes.data(), &count))
        return nullptr;

    auto *builder = wpe_buffer_formats_builder_new(device);
    wpe_buffer_formats_builder_append_group(builder, nullptr, WPE_BUFFER_FORMAT_USAGE_RENDERING);
    for (int i = 0; i < count; ++i) {
        EGLint n = 0;
        if (modifiers && modifiers(display, codes[i], 0, nullptr, nullptr, &n) && n > 0) {
            QList<EGLuint64KHR> mods(n);
            if (modifiers(display, codes[i], n, mods.data(), nullptr, &n) && n > 0) {
                for (int j = 0; j < n; ++j)
                    wpe_buffer_formats_builder_append_format(builder, codes[i], mods[j]);
                continue;
            }
        }
        wpe_buffer_formats_builder_append_format(builder, codes[i], DRM_FORMAT_MOD_INVALID);
    }
    return wpe_buffer_formats_builder_end(builder);
}

static WPEToplevel *newToplevel(WPEDisplay *display)
{
    return WPE_TOPLEVEL(g_object_new(omaweb_toplevel_get_type(), "display", display, "max-views", 1u, nullptr));
}

static WPEView *omawebDisplayCreateView(WPEDisplay *display)
{
    auto *view = WPE_VIEW(g_object_new(omaweb_view_get_type(), "display", display, nullptr));
    WPEToplevel *toplevel = newToplevel(display);
    wpe_view_set_toplevel(view, toplevel);
    g_object_unref(toplevel);
    return view;
}

static WPEToplevel *omawebDisplayCreateToplevel(WPEDisplay *display, guint)
{
    return newToplevel(display);
}

static WPEDRMDevice *omawebDisplayGetDRMDevice(WPEDisplay *display)
{
    return OMAWEB_DISPLAY(display)->drmDevice;
}

static WPEInputMethodContext *omawebDisplayCreateInputMethodContext(WPEDisplay *, WPEView *view)
{
    return WPE_INPUT_METHOD_CONTEXT(g_object_new(omaweb_im_context_get_type(), "view", view, nullptr));
}

namespace {
struct FenceFunctions {
    PFNEGLCREATESYNCKHRPROC create;
    PFNEGLWAITSYNCKHRPROC wait;
    PFNEGLDESTROYSYNCKHRPROC destroy;
    PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup;
};

const FenceFunctions &fences()
{
    static const FenceFunctions functions{
        reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(eglGetProcAddress("eglCreateSyncKHR")),
        reinterpret_cast<PFNEGLWAITSYNCKHRPROC>(eglGetProcAddress("eglWaitSyncKHR")),
        reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(eglGetProcAddress("eglDestroySyncKHR")),
        reinterpret_cast<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>(eglGetProcAddress("eglDupNativeFenceFDANDROID"))
    };
    return functions;
}
}

static gboolean supportsExplicitSync(OmawebDisplay *self, omaweb::WaylandDisplay *wayland, EGLDisplay eglDisplay)
{
    // A wl_buffer.release covers compositor reads. Without an explicit-sync
    // Wayland protocol WPE monitors the producer fence before render_buffer.
    if (OMAWEB_DEV_SWITCH("OMAWEB_EXPLICIT_SYNC") == "0")
        return FALSE;
    if (self->mode == RenderMode::WaylandSubsurface)
        return wayland && wayland->hasExplicitSync();
    if (self->mode != RenderMode::OpenGL)
        return FALSE;
    const auto extensions = QByteArray(eglQueryString(eglDisplay, EGL_EXTENSIONS)).split(' ');
    return extensions.contains("EGL_ANDROID_native_fence_sync") && extensions.contains("EGL_KHR_wait_sync")
        && fences().create && fences().wait && fences().destroy;
}

static gboolean omawebDisplayUseExplicitSync(WPEDisplay *display)
{
    return OMAWEB_DISPLAY(display)->explicitSync;
}

// WPE's importer requires handing the display to WPEDisplay. Bind the
// planes on Qt's current render thread instead. The texture keeps the
// storage alive after eglDestroyImageKHR, including across cache hits.
bool omaweb::bindDmaBuf(WPEBufferDMABuf *buffer, QString *problem)
{
    using ImageTarget = void (*)(unsigned, EGLImageKHR);
    static const auto create = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    static const auto destroy = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    static const auto bind = reinterpret_cast<ImageTarget>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    const EGLDisplay display = eglGetCurrentDisplay();
    const auto planes = wpe_buffer_dma_buf_get_n_planes(buffer);
    if (!display || !create || !destroy || !bind || !planes || planes > 4) {
        *problem = QStringLiteral("cannot import DMA-BUF into the current EGL context");
        return false;
    }

    const auto modifier = wpe_buffer_dma_buf_get_modifier(buffer);
    const bool useModifier = modifier != DRM_FORMAT_MOD_INVALID
        && QByteArray(eglQueryString(display, EGL_EXTENSIONS)).split(' ').contains("EGL_EXT_image_dma_buf_import_modifiers");
    EGLint attrs[6 + 4 * 10 + 1] = {
        EGL_WIDTH, wpe_buffer_get_width(WPE_BUFFER(buffer)),
        EGL_HEIGHT, wpe_buffer_get_height(WPE_BUFFER(buffer)),
        EGL_LINUX_DRM_FOURCC_EXT, EGLint(wpe_buffer_dma_buf_get_format(buffer))
    };
    EGLint *next = attrs + 6;
    for (guint i = 0; i < planes; ++i) {
        // Plane 3 was added with the modifiers extension and is non-contiguous.
        const EGLint fd = i == 3 ? EGL_DMA_BUF_PLANE3_FD_EXT : EGL_DMA_BUF_PLANE0_FD_EXT + 3 * i;
        *next++ = fd;
        *next++ = wpe_buffer_dma_buf_get_fd(buffer, i);
        *next++ = fd + 1;
        *next++ = EGLint(wpe_buffer_dma_buf_get_offset(buffer, i));
        *next++ = fd + 2;
        *next++ = EGLint(wpe_buffer_dma_buf_get_stride(buffer, i));
        if (useModifier) {
            *next++ = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT + 2 * i;
            *next++ = EGLint(modifier);
            *next++ = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT + 2 * i;
            *next++ = EGLint(modifier >> 32);
        }
    }
    *next = EGL_NONE;
    auto image = create(display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attrs);
    if (image == EGL_NO_IMAGE_KHR) {
        *problem = QStringLiteral("DMA-BUF import failed (EGL 0x%1)").arg(eglGetError(), 0, 16);
        return false;
    }
    bind(GL_TEXTURE_2D, image);
    destroy(display, image);
    return true;
}

bool omaweb::waitForRenderingFence(WPEBuffer *buffer, bool allowEglWait)
{
    const int fd = wpe_buffer_take_rendering_fence(buffer);
    if (fd < 0)
        return true;

    bool ready = false;
    const EGLDisplay display = allowEglWait ? eglGetCurrentDisplay() : EGL_NO_DISPLAY;
    if (display != EGL_NO_DISPLAY && WPE_IS_BUFFER_DMA_BUF(buffer)) {
        // EGL takes its fd. Retain the original for a failed import or wait.
        const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (copy >= 0) {
            const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, copy, EGL_NONE};
            const EGLSyncKHR sync = fences().create(display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
            if (sync != EGL_NO_SYNC_KHR) {
                ready = fences().wait(display, sync, 0) == EGL_TRUE;
                fences().destroy(display, sync);
            } else {
                close(copy);
            }
        }
    }
    if (!ready) {
        // Without a GPU-side wait the render thread waits, but never without
        // bound: a fence still pending after a second leaves the frame
        // undrawn (the fence goes back to the buffer for the next try).
        pollfd fence{fd, POLLIN, 0};
        QDeadlineTimer deadline(1000);
        int result;
        do {
            result = poll(&fence, 1, int(qMax<qint64>(0, deadline.remainingTime())));
        } while (result < 0 && errno == EINTR);
        ready = result > 0 && (fence.revents & POLLIN) && !(fence.revents & POLLERR);
    }
    if (ready)
        close(fd);
    else
        wpe_buffer_set_rendering_fence(buffer, fd);
    return ready;
}

int omaweb::createReleaseFence()
{
    const EGLDisplay display = eglGetCurrentDisplay();
    auto *context = QOpenGLContext::currentContext();
    if (display == EGL_NO_DISPLAY || !context || !fences().create || !fences().destroy || !fences().dup)
        return -1;
    const EGLint attrs[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, EGL_NO_NATIVE_FENCE_FD_ANDROID, EGL_NONE};
    const EGLSyncKHR sync = fences().create(display, EGL_SYNC_NATIVE_FENCE_ANDROID, attrs);
    if (sync == EGL_NO_SYNC_KHR)
        return -1;
    // The fence's fd exists once the commands before it are flushed.
    context->functions()->glFlush();
    const int fd = fences().dup(display, sync);
    fences().destroy(display, sync);
    return fd >= 0 ? fd : -1;
}

static void omawebDisplayFinalize(GObject *object)
{
    auto *self = OMAWEB_DISPLAY(object);
    if (self->drmDevice)
        wpe_drm_device_unref(self->drmDevice);
    g_clear_object(&self->screen);
    g_clear_object(&self->opaqueFormats);
    g_clear_object(&self->formats);
    g_clear_object(&self->clipboard);
    g_free(self->drmProblem);
    G_OBJECT_CLASS(omaweb_display_parent_class)->finalize(object);
}

static void omaweb_display_init(OmawebDisplay *self)
{
    self->mode = RenderMode::Software;
    self->drmDevice = nullptr;
    self->drmProblem = nullptr;
}

static void omaweb_display_class_init(OmawebDisplayClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = omawebDisplayFinalize;
    auto *displayClass = WPE_DISPLAY_CLASS(klass);
    displayClass->connect = [](WPEDisplay *, GError **) -> gboolean { return TRUE; };
    displayClass->create_view = omawebDisplayCreateView;
    displayClass->create_toplevel = omawebDisplayCreateToplevel;
    displayClass->get_preferred_buffer_formats = [](WPEDisplay *display) -> WPEBufferFormats * {
        auto *formats = OMAWEB_DISPLAY(display)->formats;
        return formats ? WPE_BUFFER_FORMATS(g_object_ref(formats)) : nullptr;
    };
    displayClass->get_n_screens = [](WPEDisplay *display) -> guint { return OMAWEB_DISPLAY(display)->screen ? 1 : 0; };
    displayClass->get_screen = [](WPEDisplay *display, guint index) -> WPEScreen * {
        return index == 0 ? reinterpret_cast<WPEScreen *>(OMAWEB_DISPLAY(display)->screen) : nullptr;
    };
    displayClass->use_explicit_sync = omawebDisplayUseExplicitSync;
    displayClass->get_drm_device = omawebDisplayGetDRMDevice;
    displayClass->create_input_method_context = omawebDisplayCreateInputMethodContext;
    displayClass->get_clipboard = [](WPEDisplay *display) -> WPEClipboard * { // transfer none
        auto *self = OMAWEB_DISPLAY(display);
        if (!self->clipboard)
            self->clipboard = omaweb::createClipboard(display);
        return self->clipboard;
    };
}

// --- toplevel --------------------------------------------------------------

static gboolean omawebToplevelResize(WPEToplevel *toplevel, int width, int height)
{
    wpe_toplevel_resized(toplevel, width, height);
    wpe_toplevel_foreach_view(toplevel, [](WPEToplevel *toplevel, WPEView *view, gpointer) -> gboolean {
        int w = 0, h = 0;
        wpe_toplevel_get_size(toplevel, &w, &h);
        wpe_view_resized(view, w, h);
        return FALSE;
    }, nullptr);
    return TRUE;
}

// The display exposes WPE's real EGL formats and modifiers. An opaque
// toplevel can prefer XRGB without changing what transparent views see.
static WPEBufferFormats *omawebToplevelFormats(WPEToplevel *toplevel)
{
    if (!reinterpret_cast<OmawebToplevel *>(toplevel)->opaque)
        return nullptr;
    auto *display = wpe_toplevel_get_display(toplevel);
    auto *self = OMAWEB_DISPLAY(display);
    if (self->opaqueFormats)
        return self->opaqueFormats;
    auto *formats = wpe_display_get_preferred_buffer_formats(display);
    if (!formats)
        return nullptr;

    auto *builder = wpe_buffer_formats_builder_new(wpe_buffer_formats_get_device(formats));
    for (guint g = 0; g < wpe_buffer_formats_get_n_groups(formats); ++g) {
        const auto usage = wpe_buffer_formats_get_group_usage(formats, g);
        wpe_buffer_formats_builder_append_group(builder, wpe_buffer_formats_get_group_device(formats, g), usage);
        const auto count = wpe_buffer_formats_get_group_n_formats(formats, g);
        for (bool preferred : {true, false}) {
            for (guint f = 0; f < count; ++f) {
                const auto code = wpe_buffer_formats_get_format_fourcc(formats, g, f);
                const bool opaque = usage == WPE_BUFFER_FORMAT_USAGE_RENDERING
                    && (code == DRM_FORMAT_XRGB8888 || code == DRM_FORMAT_XBGR8888);
                if (preferred != opaque)
                    continue;
                auto *mods = wpe_buffer_formats_get_format_modifiers(formats, g, f);
                for (guint m = 0; m < mods->len; ++m)
                    wpe_buffer_formats_builder_append_format(builder, code, g_array_index(mods, guint64, m));
            }
        }
    }
    self->opaqueFormats = wpe_buffer_formats_builder_end(builder);
    return self->opaqueFormats;
}

static void omaweb_toplevel_init(OmawebToplevel *) { }

static void omaweb_toplevel_class_init(OmawebToplevelClass *klass)
{
    if (OMAWEB_DEV_SWITCH("OMAWEB_WPE_PREFERRED_FORMATS") != "0")
        WPE_TOPLEVEL_CLASS(klass)->get_preferred_buffer_formats = omawebToplevelFormats;
    WPE_TOPLEVEL_CLASS(klass)->set_fullscreen = [](WPEToplevel *top, gboolean fullscreen) -> gboolean {
        ViewSink *sink = nullptr;
        wpe_toplevel_foreach_view(top, [](WPEToplevel *, WPEView *view, gpointer data) -> gboolean {
            *static_cast<ViewSink **>(data) = OMAWEB_VIEW(view)->sink;
            return TRUE;
        }, &sink);
        return sink && sink->setFullscreen(fullscreen);
    };
    WPE_TOPLEVEL_CLASS(klass)->get_screen = [](WPEToplevel *top) {
        return reinterpret_cast<WPEScreen *>(OMAWEB_DISPLAY(wpe_toplevel_get_display(top))->screen);
    };
    WPE_TOPLEVEL_CLASS(klass)->resize = omawebToplevelResize;
}

// --- view ------------------------------------------------------------------

static gboolean omawebViewRenderBuffer(WPEView *view, WPEBuffer *buffer, const WPERectangle *damage, guint nDamage, GError **error)
{
    auto *self = OMAWEB_VIEW(view);
    if (!self->sink || !self->sink->renderBuffer(buffer, damage, nDamage)) {
        g_set_error_literal(error, WPE_VIEW_ERROR, WPE_VIEW_ERROR_RENDER_FAILED, "Omaweb view is not shown");
        return FALSE;
    }
    return TRUE;
}

static void omawebViewSetCursorFromName(WPEView *view, const char *name)
{
    if (auto *sink = OMAWEB_VIEW(view)->sink)
        sink->setCursorName(name);
}

bool omaweb::viewIsOpaque(WPEView *view)
{
    const int w = wpe_view_get_width(view);
    const int h = wpe_view_get_height(view);
    const auto &rect = OMAWEB_VIEW(view)->opaqueRect;
    return w > 0 && h > 0 && rect.x == 0 && rect.y == 0 && rect.width >= w && rect.height >= h;
}

static void omawebViewSetOpaqueRectangles(WPEView *view, WPERectangle *rects, guint count)
{
    // One rectangle covering the whole view is WebKit's opaque background
    // hint. Keep blending for partial regions and absent hints.
    OMAWEB_VIEW(view)->opaqueRect = count == 1 ? rects[0] : WPERectangle{};
    if (auto *top = wpe_view_get_toplevel(view)) {
        auto *self = reinterpret_cast<OmawebToplevel *>(top);
        const bool opaque = omaweb::viewIsOpaque(view);
        if (self->opaque != opaque) {
            self->opaque = opaque;
            if (WPE_TOPLEVEL_GET_CLASS(top)->get_preferred_buffer_formats)
                wpe_toplevel_preferred_buffer_formats_changed(top);
        }
    }
}

static void omaweb_view_init(OmawebView *self)
{
    self->sink = nullptr;
}

static void omaweb_view_class_init(OmawebViewClass *klass)
{
    auto *viewClass = WPE_VIEW_CLASS(klass);
    viewClass->set_opaque_rectangles = omawebViewSetOpaqueRectangles;
    viewClass->render_buffer = omawebViewRenderBuffer;
    viewClass->set_cursor_from_name = omawebViewSetCursorFromName;
}

// --- input method context --------------------------------------------------

static void omawebIMGetPreeditString(WPEInputMethodContext *context, gchar **text, GList **underlines, guint *cursorOffset)
{
    auto *self = OMAWEB_IM_CONTEXT(context);
    if (text)
        *text = g_strdup(self->preedit->constData());
    if (underlines) {
        *underlines = nullptr;
        const glong length = g_utf8_strlen(self->preedit->constData(), -1);
        if (length > 0)
            *underlines = g_list_append(nullptr, wpe_input_method_underline_new(0, guint(length)));
    }
    if (cursorOffset)
        *cursorOffset = guint(qMax(0, self->preeditCursor));
}

static gboolean omawebIMFilterKeyEvent(WPEInputMethodContext *, WPEEvent *)
{
    // Qt runs the input method before key events reach the item: composed
    // text arrives as QInputMethodEvent, so plain key events pass through.
    return FALSE;
}

static void omawebIMFocusIn(WPEInputMethodContext *context)
{
    if (auto *sink = sinkForContext(context))
        sink->imeFocusIn(context);
}

static void omawebIMFocusOut(WPEInputMethodContext *context)
{
    if (auto *sink = sinkForContext(context))
        sink->imeFocusOut(context);
}

static void omawebIMSetCursorArea(WPEInputMethodContext *context, int x, int y, int width, int height)
{
    if (auto *sink = sinkForContext(context))
        sink->imeCursorArea(x, y, width, height);
}

static void omawebIMSetSurrounding(WPEInputMethodContext *context, const gchar *text, guint length, guint cursorIndex, guint selectionIndex)
{
    auto *sink = sinkForContext(context);
    if (!sink || !text)
        return;
    // WebKit gives byte offsets into UTF-8; Qt counts UTF-16 units.
    const QByteArray bytes(text, int(length));
    const int cursor = QString::fromUtf8(bytes.left(int(qMin(cursorIndex, length)))).size();
    const int anchor = QString::fromUtf8(bytes.left(int(qMin(selectionIndex, length)))).size();
    sink->imeSurrounding(QString::fromUtf8(bytes), cursor, anchor);
}

static void omawebIMReset(WPEInputMethodContext *context)
{
    auto *self = OMAWEB_IM_CONTEXT(context);
    self->preedit->clear();
    self->preeditCursor = 0;
    if (auto *sink = sinkForContext(context))
        sink->imeReset();
}

static void omawebIMFinalize(GObject *object)
{
    delete OMAWEB_IM_CONTEXT(object)->preedit;
    G_OBJECT_CLASS(omaweb_im_context_parent_class)->finalize(object);
}

static void omaweb_im_context_init(OmawebIMContext *self)
{
    self->preedit = new QByteArray;
    self->preeditCursor = 0;
}

static void omaweb_im_context_class_init(OmawebIMContextClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = omawebIMFinalize;
    auto *imClass = WPE_INPUT_METHOD_CONTEXT_CLASS(klass);
    imClass->get_preedit_string = omawebIMGetPreeditString;
    imClass->filter_key_event = omawebIMFilterKeyEvent;
    imClass->focus_in = omawebIMFocusIn;
    imClass->focus_out = omawebIMFocusOut;
    imClass->set_cursor_area = omawebIMSetCursorArea;
    imClass->set_surrounding = omawebIMSetSurrounding;
    imClass->reset = omawebIMReset;
}

// ---------------------------------------------------------------------------
// C++ entry points
// ---------------------------------------------------------------------------

namespace omaweb {

WPEDisplay *createDisplay(RenderMode mode, void *eglDisplay, WaylandDisplay *wayland, QString *error)
{
    if (mode == RenderMode::OpenGL && !eglDisplay) {
        if (error)
            *error = QStringLiteral("Qt has no EGL display");
        return nullptr;
    }
    auto *self = OMAWEB_DISPLAY(g_object_new(omaweb_display_get_type(), nullptr));
    self->mode = mode;
    if (mode == RenderMode::OpenGL) {
        // Without a DRM render node WebKit falls back to shared memory.
        if (lookUpDrmDevice(self, eglDisplay))
            self->formats = eglFormats(eglDisplay, self->drmDevice);
    } else if (wayland) {
        self->drmDevice = wpe_drm_device_ref(wayland->device);
        self->formats = WPE_BUFFER_FORMATS(g_object_ref(wayland->formats));
    }
    self->explicitSync = supportsExplicitSync(self, wayland, eglDisplay);
    if (mode == RenderMode::WaylandSubsurface && OMAWEB_DEV_SWITCH("OMAWEB_WPE_SCREEN") != "0") {
        if (auto *output = QGuiApplication::primaryScreen())
            self->screen = createScreen(*output);
    }
    GError *gerror = nullptr;
    if (!wpe_display_connect(WPE_DISPLAY(self), &gerror)) {
        if (error)
            *error = QString::fromUtf8(gerror ? gerror->message : "unknown error");
        g_clear_error(&gerror);
        g_object_unref(self);
        return nullptr;
    }
    // A late compositor release can still hold the previous display via
    // its WPEView. WebKit looks up the primary's DRM node at process launch.
    if (wpe_display_get_primary() != WPE_DISPLAY(self))
        wpe_display_set_primary(WPE_DISPLAY(self));
    // The input devices decide what the page sees in CSS (pointer: coarse
    // with a touchscreen) and whether touch events are on.
    wpe_display_set_available_input_devices(WPE_DISPLAY(self),
        static_cast<WPEAvailableInputDevices>(WPE_AVAILABLE_INPUT_DEVICE_TOUCHSCREEN | WPE_AVAILABLE_INPUT_DEVICE_KEYBOARD | WPE_AVAILABLE_INPUT_DEVICE_MOUSE));
    return WPE_DISPLAY(self);
}

void setScreenVisible(WPEDisplay *display, bool visible)
{
    if (auto *screen = OMAWEB_DISPLAY(display)->screen)
        screen->observer->clock->setVisible(visible);
}

void stopScreenClock(WPEDisplay *display)
{
    if (auto *screen = OMAWEB_DISPLAY(display)->screen)
        screen->observer->clock->stop();
}

void screenFrameRequested(WPEDisplay *display, const void *view)
{
    if (auto *screen = OMAWEB_DISPLAY(display)->screen)
        screen->observer->clock->requested(view);
}

void screenFrameFinished(WPEDisplay *display, const void *view, std::optional<uint32_t> timestamp)
{
    if (auto *screen = OMAWEB_DISPLAY(display)->screen)
        screen->observer->clock->finished(view, timestamp);
}

void updateScreen(WPEDisplay *display, const QScreen &output)
{
    if (!OMAWEB_IS_DISPLAY(display))
        return;
    if (auto *screen = OMAWEB_DISPLAY(display)->screen) {
        describeScreen(screen, output);
        screen->observer->clock->setPeriod(milliHzOf(output));
    }
}

RenderMode displayMode(WPEDisplay *display)
{
    return OMAWEB_IS_DISPLAY(display) ? OMAWEB_DISPLAY(display)->mode : RenderMode::Software;
}

bool displayHasDrmDevice(WPEDisplay *display)
{
    return OMAWEB_IS_DISPLAY(display) && OMAWEB_DISPLAY(display)->drmDevice;
}

QString displayDrmProblem(WPEDisplay *display)
{
    if (!OMAWEB_IS_DISPLAY(display))
        return QStringLiteral("not an Omaweb display");
    auto *self = OMAWEB_DISPLAY(display);
    if (self->mode == RenderMode::Software)
        return QStringLiteral("software rendering");
    return QString::fromUtf8(self->drmProblem ? self->drmProblem : "");
}

void setViewSink(WPEView *view, ViewSink *sink)
{
    if (OMAWEB_IS_VIEW(view))
        OMAWEB_VIEW(view)->sink = sink;
}

void resizeView(WPEView *view, int width, int height)
{
    if (auto *toplevel = wpe_view_get_toplevel(view))
        wpe_toplevel_resize(toplevel, width, height);
}

void setViewScale(WPEView *view, double scale)
{
    if (auto *toplevel = wpe_view_get_toplevel(view)) {
        if (wpe_toplevel_get_scale(toplevel) != scale)
            wpe_toplevel_scale_changed(toplevel, scale);
    }
}

void setViewActive(WPEView *view, bool active)
{
    if (auto *toplevel = wpe_view_get_toplevel(view)) {
        auto state = wpe_toplevel_get_state(toplevel);
        auto next = static_cast<WPEToplevelState>(active ? (state | WPE_TOPLEVEL_STATE_ACTIVE) : (state & ~WPE_TOPLEVEL_STATE_ACTIVE));
        if (next != state)
            wpe_toplevel_state_changed(toplevel, next);
    }
}

void imeCommit(WPEInputMethodContext *context, const QString &text)
{
    if (!context || text.isEmpty())
        return;
    g_signal_emit_by_name(context, "committed", text.toUtf8().constData());
}

void imeSetPreedit(WPEInputMethodContext *context, const QString &text, int cursor)
{
    if (!context || !OMAWEB_IS_IM_CONTEXT(context))
        return;
    auto *self = OMAWEB_IM_CONTEXT(context);
    const bool wasEmpty = self->preedit->isEmpty();
    const QByteArray next = text.toUtf8();
    if (wasEmpty && next.isEmpty())
        return;
    // Qt's cursor counts UTF-16 units; WPE's counts characters.
    self->preeditCursor = int(QStringView(text).left(qBound(0, cursor, int(text.size()))).toUcs4().size());
    *self->preedit = next;
    if (wasEmpty)
        g_signal_emit_by_name(context, "preedit-started");
    g_signal_emit_by_name(context, "preedit-changed");
    if (next.isEmpty())
        g_signal_emit_by_name(context, "preedit-finished");
}

void imeDeleteSurrounding(WPEInputMethodContext *context, int offset, int count)
{
    if (!context || count <= 0)
        return;
    g_signal_emit_by_name(context, "delete-surrounding", gint(offset), guint(count));
}

} // namespace omaweb
