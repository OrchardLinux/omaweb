#include "waylandsubsurface.h"

#include "../core/devbuild.h"

#include "wpeplatform.h"
#include "linux-dmabuf-client-protocol.h"
#include "linux-drm-syncobj-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <QDeadlineTimer>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QtMath>
#include <QSocketNotifier>
#include <QtWaylandClient/private/qwaylandwindow_p.h>
#include <libdrm/drm_fourcc.h>
#include <xf86drm.h>
#include <wayland-client.h>

#include <climits>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <cstring>
#include <unistd.h>
#include <utility>

namespace omaweb {

using QtWaylandClient::QWaylandWindow;

static WPEDRMDevice *renderDevice()
{
    drmDevicePtr devices[64];
    const int count = drmGetDevices2(0, devices, 64);
    if (count < 1)
        return nullptr;
    WPEDRMDevice *result = nullptr;
    for (int i = 0; i < count && !result; ++i) {
        const auto *dev = devices[i];
        if (!(dev->available_nodes & (1 << DRM_NODE_RENDER)))
            continue;
        const char *render = dev->nodes[DRM_NODE_RENDER];
        if (access(render, R_OK | W_OK) == 0) {
            const char *primary = (dev->available_nodes & (1 << DRM_NODE_PRIMARY)) ? dev->nodes[DRM_NODE_PRIMARY] : nullptr;
            result = wpe_drm_device_new(primary, render);
        }
    }
    drmFreeDevices(devices, count);
    return result;
}

std::unique_ptr<WaylandDisplay> WaylandDisplay::probe()
{
    if (QGuiApplication::platformName() != QLatin1String("wayland"))
        return {};
    auto *native = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
    auto result = std::make_unique<WaylandDisplay>();
    if (!native || !(result->device = renderDevice()))
        return {};
    result->display = native->display();

    // Bind v3 intentionally. It enumerates renderer formats and modifiers
    // directly, including on v4+ servers, without per-surface feedback.
    auto *registry = wl_display_get_registry(result->display);
    using Formats = QList<std::pair<uint32_t, uint64_t>>;
    Formats advertised;
    struct Probe { WaylandDisplay &display; Formats &formats; } probe{*result, advertised};
    static const zwp_linux_dmabuf_v1_listener formatsListener{
        [](void *, zwp_linux_dmabuf_v1 *, uint32_t) {}, // v3 sends modifier events
        [](void *data, zwp_linux_dmabuf_v1 *, uint32_t format, uint32_t hi, uint32_t lo) {
            if (data)
                static_cast<Formats *>(data)->emplaceBack(format, (uint64_t(hi) << 32) | lo);
        }
    };
    static const wl_registry_listener globals{
        [](void *data, wl_registry *registry, uint32_t name, const char *iface, uint32_t version) {
            auto &probe = *static_cast<Probe *>(data);
            auto &d = probe.display;
            if (!strcmp(iface, "wl_compositor") && version >= 4)
                d.compositor = static_cast<wl_compositor *>(wl_registry_bind(registry, name, &wl_compositor_interface, 4));
            else if (!strcmp(iface, "wl_subcompositor"))
                d.subcompositor = static_cast<wl_subcompositor *>(wl_registry_bind(registry, name, &wl_subcompositor_interface, 1));
            else if (!strcmp(iface, wp_linux_drm_syncobj_manager_v1_interface.name) && OMAWEB_DEV_SWITCH("OMAWEB_EXPLICIT_SYNC") != "0")
                d.syncobj = static_cast<wp_linux_drm_syncobj_manager_v1 *>(wl_registry_bind(registry, name, &wp_linux_drm_syncobj_manager_v1_interface, 1));
            else if (!strcmp(iface, "wp_viewporter"))
                d.viewporter = static_cast<wp_viewporter *>(wl_registry_bind(registry, name, &wp_viewporter_interface, 1));
            else if (!strcmp(iface, "zwp_linux_dmabuf_v1") && version >= 3) {
                d.dmabuf = static_cast<zwp_linux_dmabuf_v1 *>(wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, 3));
                zwp_linux_dmabuf_v1_add_listener(d.dmabuf, &formatsListener, &probe.formats);
            }
        },
        [](void *, wl_registry *, uint32_t) {}
    };
    wl_registry_add_listener(registry, &globals, &probe);
    const int status = wl_display_roundtrip(result->display);
    wl_registry_destroy(registry);
    if (status < 0 || !result->compositor || !result->subcompositor || !result->dmabuf || !result->viewporter)
        return {};

    if (wl_display_roundtrip(result->display) < 0 || advertised.isEmpty())
        return {};
    // All v3 advertisements are sent at bind. Leave no stack pointer on the proxy.
    zwp_linux_dmabuf_v1_set_user_data(result->dmabuf, nullptr);
    auto *builder = wpe_buffer_formats_builder_new(result->device);
    wpe_buffer_formats_builder_append_group(builder, result->device, WPE_BUFFER_FORMAT_USAGE_RENDERING);
    // Advertise the RGB page formats, in preference order. Video decoder
    // planes are imported by WebKit inside its own compositor.
    bool usable = false;
    for (auto code : { DRM_FORMAT_XRGB8888, DRM_FORMAT_XBGR8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_ABGR8888 }) {
        for (auto [format, modifier] : advertised) {
            if (format == code) {
                wpe_buffer_formats_builder_append_format(builder, format, modifier);
                usable = true;
            }
        }
    }
    result->formats = wpe_buffer_formats_builder_end(builder);
    if (!usable)
        return {};
    if (result->syncobj) {
        result->drmFd = open(wpe_drm_device_get_render_node(result->device), O_RDWR | O_CLOEXEC);
        uint64_t cap = 0;
        if (result->drmFd < 0 || drmGetCap(result->drmFd, DRM_CAP_SYNCOBJ_TIMELINE, &cap) || !cap) {
            wp_linux_drm_syncobj_manager_v1_destroy(std::exchange(result->syncobj, nullptr));
            if (result->drmFd >= 0)
                close(std::exchange(result->drmFd, -1));
        }
    }
    return result;
}

WaylandDisplay::~WaylandDisplay()
{
    g_clear_object(&formats);
    if (device)
        wpe_drm_device_unref(device);
    if (syncobj)
        wp_linux_drm_syncobj_manager_v1_destroy(syncobj);
    if (drmFd >= 0)
        close(drmFd);
    if (dmabuf)
        zwp_linux_dmabuf_v1_destroy(dmabuf);
    if (viewporter)
        wp_viewporter_destroy(viewporter);
    if (subcompositor)
        wl_subcompositor_destroy(subcompositor);
    if (compositor)
        wl_compositor_destroy(compositor);
}

wl_buffer *WaylandDisplay::importBuffer(WPEBufferDMABuf *buffer) const
{
    const auto modifier = wpe_buffer_dma_buf_get_modifier(buffer);
    const QByteArray configuration = QByteArray::number(wpe_buffer_dma_buf_get_format(buffer)) + ':'
        + QByteArray::number(qulonglong(modifier)) + ':' + QByteArray::number(wpe_buffer_dma_buf_get_n_planes(buffer));
    if (failedImports.contains(configuration))
        return nullptr;
    // create_immed can terminate the Wayland connection on import failure.
    // Wait only on a pool miss, on a private queue so this cannot reenter Qt
    // or WebKit, and for a second at most: the GUI thread waits here.
    // Cached buffers and frame/release events use Qt's main queue.
    auto *queue = wl_display_create_queue(display);
    auto *wrapper = static_cast<zwp_linux_dmabuf_v1 *>(wl_proxy_create_wrapper(dmabuf));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue);
    auto *params = zwp_linux_dmabuf_v1_create_params(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    for (guint i = 0; i < wpe_buffer_dma_buf_get_n_planes(buffer); ++i) {
        zwp_linux_buffer_params_v1_add(params, wpe_buffer_dma_buf_get_fd(buffer, i), i,
            wpe_buffer_dma_buf_get_offset(buffer, i), wpe_buffer_dma_buf_get_stride(buffer, i),
            uint32_t(modifier >> 32), uint32_t(modifier));
    }
    struct Import { wl_buffer *buffer = nullptr; bool done = false; } result;
    static const zwp_linux_buffer_params_v1_listener listener{
        [](void *data, zwp_linux_buffer_params_v1 *, wl_buffer *buffer) { *static_cast<Import *>(data) = {buffer, true}; },
        [](void *data, zwp_linux_buffer_params_v1 *) { static_cast<Import *>(data)->done = true; }
    };
    zwp_linux_buffer_params_v1_add_listener(params, &listener, &result);
    zwp_linux_buffer_params_v1_create(params, wpe_buffer_get_width(WPE_BUFFER(buffer)),
        wpe_buffer_get_height(WPE_BUFFER(buffer)), wpe_buffer_dma_buf_get_format(buffer), 0);
    QDeadlineTimer deadline(1000);
    while (!result.done && wl_display_dispatch_queue_pending(display, queue) >= 0 && !result.done) {
        if (wl_display_prepare_read_queue(display, queue) != 0)
            continue; // events arrived meanwhile: dispatch them first
        wl_display_flush(display);
        pollfd pfd{wl_display_get_fd(display), POLLIN, 0};
        const int ready = poll(&pfd, 1, int(qMax<qint64>(0, deadline.remainingTime())));
        if (ready <= 0) {
            wl_display_cancel_read(display);
            if (ready == 0 || errno != EINTR)
                break;
            continue;
        }
        if (wl_display_read_events(display) < 0)
            break;
    }
    if (result.buffer)
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(result.buffer), nullptr);
    else
        failedImports.insert(configuration);
    zwp_linux_buffer_params_v1_destroy(params);
    wl_event_queue_destroy(queue);
    return result.buffer;
}

// Keep independent timelines per cached DMA-BUF. A compositor may discard
// a newer commit before it finishes sampling an older buffer.
struct Timeline {
    uint32_t handle = 0;
    uint64_t point = 0;
    wp_linux_drm_syncobj_timeline_v1 *proxy = nullptr;

    bool create(int fd, wp_linux_drm_syncobj_manager_v1 *manager)
    {
        int objectFd;
        if (drmSyncobjCreate(fd, 0, &handle) || drmSyncobjHandleToFD(fd, handle, &objectFd))
            return false;
        proxy = wp_linux_drm_syncobj_manager_v1_import_timeline(manager, objectFd);
        close(objectFd);
        return proxy;
    }

    void destroy(int fd)
    {
        if (proxy)
            wp_linux_drm_syncobj_timeline_v1_destroy(proxy);
        if (handle)
            drmSyncobjDestroy(fd, handle);
    }
};

struct BufferSync {
    explicit BufferSync(int drmFd) : fd(fcntl(drmFd, F_DUPFD_CLOEXEC, 0)) {}
    ~BufferSync()
    {
        notifier.reset();
        if (event >= 0)
            close(event);
        acquire.destroy(fd);
        release.destroy(fd);
        if (binary)
            drmSyncobjDestroy(fd, binary);
        if (fd >= 0)
            close(fd);
    }

    bool initialize(wp_linux_drm_syncobj_manager_v1 *manager)
    {
        if (fd < 0 || !acquire.create(fd, manager) || !release.create(fd, manager)
            || drmSyncobjCreate(fd, 0, &binary))
            return false;
        event = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
        if (event < 0)
            return false;
        notifier = std::make_unique<QSocketNotifier>(event, QSocketNotifier::Read);
        return true;
    }

    bool submit(wp_linux_drm_syncobj_surface_v1 *surface, int fence)
    {
        ++acquire.point;
        if (fence >= 0) {
            if (drmSyncobjImportSyncFile(fd, binary, fence)
                || drmSyncobjTransfer(fd, acquire.handle, acquire.point, binary, 0, 0))
                return false;
        } else if (drmSyncobjTimelineSignal(fd, &acquire.handle, &acquire.point, 1))
            return false;

        // Explicit-sync compositors need never send wl_buffer.release.
        // Arm before committing so even discarded commits retire safely.
        ++release.point;
        if (drmSyncobjEventfd(fd, release.handle, release.point, event, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_AVAILABLE))
            return false;
        wp_linux_drm_syncobj_surface_v1_set_acquire_point(surface, acquire.proxy, acquire.point >> 32, uint32_t(acquire.point));
        wp_linux_drm_syncobj_surface_v1_set_release_point(surface, release.proxy, release.point >> 32, uint32_t(release.point));
        return true;
    }

    bool collectRelease(WPEBuffer *buffer)
    {
        eventfd_t count;
        if (eventfd_read(event, &count) != 0)
            return false;
        if (std::exchange(waitingForSignal, false))
            return true;

        int fence;
        if (!drmSyncobjTransfer(fd, binary, 0, release.handle, release.point, 0)
            && !drmSyncobjExportSyncFile(fd, binary, &fence)) {
            wpe_buffer_set_release_fence(buffer, fence);
            return true;
        }
        // Could not hand the fence to WPE. Release only after it signals.
        waitingForSignal = true;
        if (drmSyncobjEventfd(fd, release.handle, release.point, event, 0))
            qWarning("omaweb: cannot observe the compositor release, retaining buffer");
        return false;
    }

    int fd;
    int event = -1;
    Timeline acquire, release;
    uint32_t binary = 0;
    bool waitingForSignal = false;
    std::unique_ptr<QSocketNotifier> notifier;
};

// WPE owns the cached import as object data. A submission independently
// holds the WPE buffer and view until BOTH replacement and compositor
// release, even if the WebView/window has been destroyed in the meantime.
struct WaylandSubsurface::Buffer {
    wl_buffer *proxy;
    WPEBuffer *held = nullptr;
    WPEView *view = nullptr;
    WaylandSubsurface *owner = nullptr;
    bool busy = false;
    bool explicitProxy = false;
    std::unique_ptr<BufferSync> sync;
    std::unique_ptr<QSocketNotifier> remapWait;

    bool submitExplicit(WaylandDisplay &display, wp_linux_drm_syncobj_surface_v1 *surface)
    {
        if (!sync) {
            auto state = std::make_unique<BufferSync>(display.drmFd);
            if (!state->initialize(display.syncobj))
                return false;
            QObject::connect(state->notifier.get(), &QSocketNotifier::activated, state->notifier.get(), [this] {
                if (sync->collectRelease(held))
                    completed();
            });
            sync = std::move(state);
        }
        // Keep the producer fence on the WPE buffer until retirement. A
        // remap may resubmit it even if the compositor discarded its first use.
        if (!sync->submit(surface, wpe_buffer_get_rendering_fence(held)))
            return false;
        explicitProxy = true;
        return true;
    }

    bool canReattach()
    {
        // WPE normally consumes the release fence when we retire the frame.
        // On remap we are the ones reusing its release timeline. Wait for
        // the previous point before a discarded remap can advance it.
        const int fence = wpe_buffer_get_release_fence(held);
        if (fence < 0)
            return true;
        if (!remapWait) {
            remapWait = std::make_unique<QSocketNotifier>(fence, QSocketNotifier::Read);
            QObject::connect(remapWait.get(), &QSocketNotifier::activated, remapWait.get(), [this] {
                remapWait.reset();
                wpe_buffer_set_release_fence(held, -1);
                if (owner && owner->m_waitingForRelease && !owner->attach(nullptr, 0))
                    owner->finishFrame();
            });
        }
        return false;
    }

    void listen()
    {
        static const wl_buffer_listener listener{[](void *data, wl_buffer *) {
            auto *entry = static_cast<Buffer *>(data);
            if (!entry->explicitProxy)
                entry->completed();
        }};
        wl_buffer_add_listener(proxy, &listener, this);
    }

    // Ready, or the rendering fence still pending (its fd, to wait on), or
    // failed (-2: no proxy for implicit sync, or the producer failed).
    int prepareImplicit(WaylandDisplay &display)
    {
        if (explicitProxy) {
            // Late wl_buffer.release events from an explicit commit must
            // never release an implicit submission of the same pixels.
            auto *replacement = display.importBuffer(WPE_BUFFER_DMA_BUF(held));
            if (!replacement)
                return -2;
            wl_buffer_destroy(proxy);
            proxy = replacement;
            explicitProxy = false;
            listen();
        }
        const int fence = wpe_buffer_get_rendering_fence(held);
        if (fence < 0)
            return -1;
        pollfd pfd{fence, POLLIN, 0};
        int ready;
        do {
            ready = poll(&pfd, 1, 0);
        } while (ready < 0 && errno == EINTR);
        if (ready > 0 && (pfd.revents & (POLLERR | POLLNVAL)))
            return -2;
        if (ready > 0) {
            close(wpe_buffer_take_rendering_fence(held));
            return -1;
        }
        return fence;
    }

    void releaseIfIdle()
    {
        if (owner || busy || !held)
            return;
        auto *buffer = std::exchange(held, nullptr);
        auto *target = std::exchange(view, nullptr);
        remapWait.reset();
        wpe_buffer_set_rendering_fence(buffer, -1);
        wpe_view_buffer_released(target, buffer);
        g_object_unref(target);
        g_object_unref(buffer); // may destroy this
    }

    void completed()
    {
        busy = false;
        if (owner && owner->m_waitingForRelease) {
            if (!owner->attach(nullptr, 0))
                owner->finishFrame();
        } else
            releaseIfIdle();
    }

    ~Buffer() { wl_buffer_destroy(proxy); }
};

WaylandSubsurface::WaylandSubsurface(WaylandDisplay &display, WPEView *view)
    : m_display(display), m_view(view)
{
    m_fenceDeadline.setSingleShot(true);
    m_fenceDeadline.setInterval(1000);
    connect(&m_fenceDeadline, &QTimer::timeout, this, [this] {
        // WebKit's producer never finished: show nothing, but acknowledge so
        // that WebKit renders the next frame.
        qWarning("omaweb: rendering fence pending for a second, dropping the frame");
        dropFence();
        finishFrame();
    });
}

WaylandSubsurface::~WaylandSubsurface()
{
    clear();
}

void WaylandSubsurface::setWindow(QQuickWindow *window)
{
    unmap();
    disconnect(m_created);
    disconnect(m_destroyed);
    m_window = window;
    if (!window)
        return;
    window->create();
    if (auto *native = window->nativeInterface<QNativeInterface::Private::QWaylandWindow>()) {
        m_created = connect(native, &QNativeInterface::Private::QWaylandWindow::surfaceCreated, this, &WaylandSubsurface::map);
        m_destroyed = connect(native, &QNativeInterface::Private::QWaylandWindow::surfaceDestroyed, this, &WaylandSubsurface::unmap);
    }
    map();
}

void WaylandSubsurface::setMapped(bool mapped)
{
    m_mapped = mapped;
    if (mapped)
        map();
    else
        unmap();
}

void WaylandSubsurface::map()
{
    if (m_surface || !m_mapped || !m_window || m_geometry.isEmpty())
        return;
    auto *native = m_window->nativeInterface<QNativeInterface::Private::QWaylandWindow>();
    if (!native || !(m_parent = native->surface()))
        return;
    m_surface = wl_compositor_create_surface(m_display.compositor);
    m_subsurface = wl_subcompositor_get_subsurface(m_display.subcompositor, m_surface, m_parent);
    stack();
    wl_subsurface_set_desync(m_subsurface);
    if (m_display.hasExplicitSync() && !m_syncFailed)
        m_syncSurface = wp_linux_drm_syncobj_manager_v1_get_surface(m_display.syncobj, m_surface);
    m_viewport = wp_viewporter_get_viewport(m_display.viewporter, m_surface);
    auto *empty = wl_compositor_create_region(m_display.compositor);
    wl_surface_set_input_region(m_surface, empty);
    wl_region_destroy(empty);
    updateGeometry();
    setOpaqueRegion();
    if (m_current) {
        if (m_current->busy)
            m_waitingForRelease = true;
        else if (!attach(nullptr, 0))
            finishFrame();
    }
}

void WaylandSubsurface::stack()
{
    if (m_above)
        wl_subsurface_place_above(m_subsurface, m_parent);
    else
        wl_subsurface_place_below(m_subsurface, m_parent);
}

void WaylandSubsurface::setAbove(bool above)
{
    if (m_above == above)
        return;
    m_above = above;
    if (m_surface) {
        stack();
        wl_surface_commit(m_parent);
    }
}

void WaylandSubsurface::unmap()
{
    m_waitingForRelease = false;
    dropFence();
    if (m_surface) {
        wl_surface_attach(m_surface, nullptr, 0, 0);
        wl_surface_commit(m_surface);
        if (m_syncSurface)
            wp_linux_drm_syncobj_surface_v1_destroy(std::exchange(m_syncSurface, nullptr));
        wp_viewport_destroy(m_viewport);
        wl_subsurface_destroy(m_subsurface);
        wl_surface_destroy(m_surface);
        m_surface = nullptr;
        m_parent = nullptr;
        m_surfaceGeometry = {};
        m_bufferSize = {};
    }
    // A hidden surface may never receive frame.done. Keep its last buffer
    // for a static page when Qt recreates the parent on the next show.
    finishFrame();
}

void WaylandSubsurface::setGeometry(const QRectF &geometry)
{
    m_geometry = geometry;
    if (geometry.isEmpty())
        unmap();
    else if (!m_surface)
        map();
    else
        updateGeometry();
}

void WaylandSubsurface::updateGeometry()
{
    auto *platform = static_cast<QWaylandWindow *>(m_window->handle());
    const auto margins = platform->clientSideMargins();
    const qreal factor = m_window->devicePixelRatio() / platform->devicePixelRatio();
    const QRect geometry((m_geometry.topLeft() * factor).toPoint() + QPoint(margins.left(), margins.top()),
        (m_geometry.size() * factor).toSize().expandedTo(QSize(1, 1)));
    if (m_surfaceGeometry == geometry)
        return;
    m_surfaceGeometry = geometry;
    wl_subsurface_set_position(m_subsurface, geometry.x(), geometry.y());
    applyViewport();
    wl_surface_commit(m_surface);
    // Subsurface stacking and position take effect on a parent commit,
    // even in desynchronized mode. The software chrome may be idle.
    wl_surface_commit(m_parent);
}

// A resize (the keyboard opening, a rotation) reaches WebKit before its frame
// at the new size comes back. Until then the last frame stays at its own
// scale, from the top left and cut to the view: never stretched to the new
// size. A difference of a pixel from rounding is still filled.
void WaylandSubsurface::applyViewport()
{
    const QSize area = m_surfaceGeometry.size();
    auto *platform = m_window ? static_cast<QWaylandWindow *>(m_window->handle()) : nullptr;
    const qreal scale = platform ? platform->devicePixelRatio() : 1.0;
    const QSizeF frame = QSizeF(m_bufferSize) / scale;
    if (m_bufferSize.isEmpty() || area.isEmpty() || scale <= 0
        || (qAbs(frame.width() - area.width()) <= 1 && qAbs(frame.height() - area.height()) <= 1)) {
        wp_viewport_set_source(m_viewport, wl_fixed_from_int(-1), wl_fixed_from_int(-1), wl_fixed_from_int(-1), wl_fixed_from_int(-1));
        wp_viewport_set_destination(m_viewport, area.width(), area.height());
        return;
    }
    const int width = qMax(1, qMin(area.width(), qFloor(frame.width())));
    const int height = qMax(1, qMin(area.height(), qFloor(frame.height())));
    wp_viewport_set_source(m_viewport, wl_fixed_from_int(0), wl_fixed_from_int(0),
        wl_fixed_from_double(qMin<qreal>(m_bufferSize.width(), width * scale)),
        wl_fixed_from_double(qMin<qreal>(m_bufferSize.height(), height * scale)));
    wp_viewport_set_destination(m_viewport, width, height);
}

WaylandSubsurface::Present WaylandSubsurface::present(WPEBufferDMABuf *buffer, const WPERectangle *damage, guint n, bool opaque)
{
    static const GQuark key = g_quark_from_static_string("omaweb-wl-buffer");
    auto *entry = static_cast<Buffer *>(g_object_get_qdata(G_OBJECT(buffer), key));
    if (!entry) {
        auto *proxy = m_display.importBuffer(buffer);
        if (!proxy)
            return Present::Failed;
        entry = new Buffer{proxy};
        entry->listen();
        g_object_set_qdata_full(G_OBJECT(buffer), key, entry, [](gpointer data) { delete static_cast<Buffer *>(data); });
    }
    if (entry->held)
        return Present::Failed;
    if (!m_surface)
        map();
    const bool first = !m_current;
    finishFrame();
    retireBuffer();
    m_current = entry;
    entry->held = WPE_BUFFER(g_object_ref(buffer));
    entry->view = WPE_VIEW(g_object_ref(m_view));
    entry->owner = this;
    m_needsAck = true;
    if (m_opaque != opaque) {
        m_opaque = opaque;
        if (m_surface)
            setOpaqueRegion();
    }
    if (!m_surface) {
        finishFrame();
        return Present::Hidden;
    }
    if (!attach(damage, first ? 0 : n)) {
        // Nothing was committed or acknowledged: hand the frame back to the
        // caller, which shows it another way and releases it then.
        m_current = nullptr;
        m_needsAck = false;
        entry->owner = nullptr;
        g_clear_object(&entry->view);
        g_clear_object(&entry->held);
        return Present::Failed;
    }
    return Present::Submitted;
}

void WaylandSubsurface::setOpaqueRegion()
{
    wl_region *region = nullptr;
    if (m_opaque) {
        region = wl_compositor_create_region(m_display.compositor);
        wl_region_add(region, 0, 0, INT_MAX, INT_MAX);
    }
    wl_surface_set_opaque_region(m_surface, region);
    if (region)
        wl_region_destroy(region);
}

bool WaylandSubsurface::attach(const WPERectangle *damage, guint n)
{
    m_waitingForRelease = !m_current->canReattach();
    if (m_waitingForRelease)
        return true;
    if (m_syncSurface && !m_current->submitExplicit(m_display, m_syncSurface)) {
        qWarning("omaweb: DRM syncobj submission failed, waiting for rendering fences on this subsurface");
        wp_linux_drm_syncobj_surface_v1_destroy(std::exchange(m_syncSurface, nullptr));
        m_syncFailed = true;
    }
    if (!m_syncSurface) {
        const int fence = m_current->prepareImplicit(m_display);
        if (fence == -2)
            return false;
        if (fence >= 0) {
            waitForFence(fence);
            return true;
        }
    }
    m_current->busy = true;
    const QSize bufferSize(wpe_buffer_get_width(m_current->held), wpe_buffer_get_height(m_current->held));
    if (bufferSize != m_bufferSize) {
        // The viewport's source must lie inside the buffer of this commit.
        m_bufferSize = bufferSize;
        applyViewport();
    }
    wl_surface_attach(m_surface, m_current->proxy, 0, 0);
    if (n) {
        for (guint i = 0; i < n; ++i)
            wl_surface_damage_buffer(m_surface, damage[i].x, damage[i].y, damage[i].width, damage[i].height);
    } else {
        wl_surface_damage_buffer(m_surface, 0, 0, INT_MAX, INT_MAX);
    }
    if (m_needsAck) {
        static const wl_callback_listener listener{
            [](void *data, wl_callback *, uint32_t time) { static_cast<WaylandSubsurface *>(data)->finishFrame(time); }
        };
        m_frame = wl_surface_frame(m_surface);
        wl_callback_add_listener(m_frame, &listener, this);
        screenFrameRequested(wpe_view_get_display(m_view), this);
    }
    wl_surface_commit(m_surface);
    return true;
}

void WaylandSubsurface::waitForFence(int fd)
{
    dropFence();
    m_fenceWait = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    connect(m_fenceWait.get(), &QSocketNotifier::activated, this, [this] {
        dropFence();
        if (m_current && m_surface && !attach(nullptr, 0))
            finishFrame(); // the producer failed: acknowledge, show nothing new
    });
    m_fenceDeadline.start();
}

void WaylandSubsurface::dropFence()
{
    m_fenceDeadline.stop();
    m_fenceWait.reset();
}

void WaylandSubsurface::finishFrame(std::optional<uint32_t> timestamp)
{
    const bool requested = m_frame != nullptr;
    if (requested)
        wl_callback_destroy(std::exchange(m_frame, nullptr));
    if (std::exchange(m_needsAck, false))
        wpe_view_buffer_rendered(m_view, m_current->held);
    if (requested)
        screenFrameFinished(wpe_view_get_display(m_view), this, timestamp);
}

void WaylandSubsurface::retireBuffer()
{
    m_waitingForRelease = false;
    if (auto *old = std::exchange(m_current, nullptr)) {
        old->owner = nullptr;
        old->releaseIfIdle();
    }
}

void WaylandSubsurface::clear()
{
    unmap();
    retireBuffer();
}

} // namespace omaweb
