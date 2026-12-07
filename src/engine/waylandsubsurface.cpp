#include "waylandsubsurface.h"

#include "linux-dmabuf-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <QGuiApplication>
#include <QQuickWindow>
#include <QtWaylandClient/private/qwaylandwindow_p.h>
#include <libdrm/drm_fourcc.h>
#include <xf86drm.h>
#include <wayland-client.h>

#include <climits>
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
    return result;
}

WaylandDisplay::~WaylandDisplay()
{
    g_clear_object(&formats);
    if (device)
        wpe_drm_device_unref(device);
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
    // create_immed can terminate the Wayland connection on import failure.
    // Wait only on a pool miss, on a private queue so this cannot reenter Qt
    // or WebKit. Cached buffers and frame/release events use Qt's main queue.
    auto *queue = wl_display_create_queue(display);
    auto *wrapper = static_cast<zwp_linux_dmabuf_v1 *>(wl_proxy_create_wrapper(dmabuf));
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue);
    auto *params = zwp_linux_dmabuf_v1_create_params(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    const auto modifier = wpe_buffer_dma_buf_get_modifier(buffer);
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
    while (!result.done && wl_display_dispatch_queue(display, queue) >= 0) {}
    if (result.buffer)
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(result.buffer), nullptr);
    zwp_linux_buffer_params_v1_destroy(params);
    wl_event_queue_destroy(queue);
    return result.buffer;
}

// WPE owns the cached import as object data. A submission independently
// holds the WPE buffer and view until BOTH replacement and compositor
// release, even if the WebView/window has been destroyed in the meantime.
struct WaylandSubsurface::Buffer {
    wl_buffer *proxy;
    WPEBuffer *held = nullptr;
    WPEView *view = nullptr;
    WaylandSubsurface *owner = nullptr;
    bool busy = false;

    void releaseIfIdle()
    {
        if (owner || busy || !held)
            return;
        auto *buffer = std::exchange(held, nullptr);
        auto *target = std::exchange(view, nullptr);
        wpe_view_buffer_released(target, buffer);
        g_object_unref(target);
        g_object_unref(buffer); // may destroy this
    }

    static void released(void *data, wl_buffer *)
    {
        auto *self = static_cast<Buffer *>(data);
        self->busy = false;
        if (self->owner && self->owner->m_waitingForRelease)
            self->owner->attach(nullptr, 0);
        else
            self->releaseIfIdle();
    }

    ~Buffer() { wl_buffer_destroy(proxy); }
};

WaylandSubsurface::WaylandSubsurface(WaylandDisplay &display, WPEView *view)
    : m_display(display), m_view(view) {}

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
    m_viewport = wp_viewporter_get_viewport(m_display.viewporter, m_surface);
    auto *empty = wl_compositor_create_region(m_display.compositor);
    wl_surface_set_input_region(m_surface, empty);
    wl_region_destroy(empty);
    updateGeometry();
    setOpaqueRegion();
    if (m_current) {
        if (m_current->busy)
            m_waitingForRelease = true;
        else
            attach(nullptr, 0);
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
    if (m_surface) {
        wl_surface_attach(m_surface, nullptr, 0, 0);
        wl_surface_commit(m_surface);
        wp_viewport_destroy(m_viewport);
        wl_subsurface_destroy(m_subsurface);
        wl_surface_destroy(m_surface);
        m_surface = nullptr;
        m_parent = nullptr;
        m_surfaceGeometry = {};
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
    wp_viewport_set_destination(m_viewport, geometry.width(), geometry.height());
    wl_surface_commit(m_surface);
    // Subsurface stacking and position take effect on a parent commit,
    // even in desynchronized mode. The software chrome may be idle.
    wl_surface_commit(m_parent);
}

bool WaylandSubsurface::present(WPEBufferDMABuf *buffer, const WPERectangle *damage, guint n, bool opaque)
{
    static const GQuark key = g_quark_from_static_string("omaweb-wl-buffer");
    auto *entry = static_cast<Buffer *>(g_object_get_qdata(G_OBJECT(buffer), key));
    if (!entry) {
        auto *proxy = m_display.importBuffer(buffer);
        if (!proxy)
            return false;
        entry = new Buffer{proxy};
        static const wl_buffer_listener listener{Buffer::released};
        wl_buffer_add_listener(proxy, &listener, entry);
        g_object_set_qdata_full(G_OBJECT(buffer), key, entry, [](gpointer data) { delete static_cast<Buffer *>(data); });
    }
    if (entry->held)
        return false;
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
    if (m_surface)
        attach(damage, first ? 0 : n);
    else
        finishFrame();
    return true;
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

void WaylandSubsurface::attach(const WPERectangle *damage, guint n)
{
    m_waitingForRelease = false;
    m_current->busy = true;
    wl_surface_attach(m_surface, m_current->proxy, 0, 0);
    if (n) {
        for (guint i = 0; i < n; ++i)
            wl_surface_damage_buffer(m_surface, damage[i].x, damage[i].y, damage[i].width, damage[i].height);
    } else {
        wl_surface_damage_buffer(m_surface, 0, 0, INT_MAX, INT_MAX);
    }
    if (m_needsAck) {
        static const wl_callback_listener listener{
            [](void *data, wl_callback *, uint32_t) { static_cast<WaylandSubsurface *>(data)->finishFrame(); }
        };
        m_frame = wl_surface_frame(m_surface);
        wl_callback_add_listener(m_frame, &listener, this);
    }
    wl_surface_commit(m_surface);
}

void WaylandSubsurface::finishFrame()
{
    if (m_frame)
        wl_callback_destroy(std::exchange(m_frame, nullptr));
    if (std::exchange(m_needsAck, false))
        wpe_view_buffer_rendered(m_view, m_current->held);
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
