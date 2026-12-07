#pragma once

#include <wpe/wpe-platform.h>

#include <QObject>
#include <QPointer>
#include <QRect>
#include <memory>

class QQuickWindow;
struct wl_buffer;
struct wl_callback;
struct wl_compositor;
struct wl_display;
struct wl_subcompositor;
struct wl_subsurface;
struct wl_surface;
struct wp_viewport;
struct wp_viewporter;
struct zwp_linux_dmabuf_v1;

namespace omaweb {

// The globals and DRM device are negotiated before choosing a Qt renderer.
class WaylandDisplay
{
public:
    static std::unique_ptr<WaylandDisplay> probe();
    ~WaylandDisplay();
    WPEDRMDevice *device = nullptr;
    WPEBufferFormats *formats = nullptr;

private:
    friend class WaylandSubsurface;
    wl_buffer *importBuffer(WPEBufferDMABuf *) const;
    wl_display *display = nullptr; // Qt owns the connection
    wl_compositor *compositor = nullptr;
    wl_subcompositor *subcompositor = nullptr;
    zwp_linux_dmabuf_v1 *dmabuf = nullptr;
    wp_viewporter *viewporter = nullptr;
};

class WaylandSubsurface : public QObject
{
public:
    WaylandSubsurface(WaylandDisplay &, WPEView *);
    ~WaylandSubsurface() override;
    void setWindow(QQuickWindow *);
    void setGeometry(const QRectF &);
    void setMapped(bool);
    void setAbove(bool);
    void clear();
    bool present(WPEBufferDMABuf *, const WPERectangle *, guint, bool opaque);

private:
    struct Buffer;
    void map();
    void unmap();
    void updateGeometry();
    void setOpaqueRegion();
    void stack();
    void attach(const WPERectangle *, guint);
    void finishFrame();
    void retireBuffer();

    WaylandDisplay &m_display;
    WPEView *m_view;
    QPointer<QQuickWindow> m_window;
    QMetaObject::Connection m_created, m_destroyed;
    wl_surface *m_parent = nullptr;
    wl_surface *m_surface = nullptr;
    wl_subsurface *m_subsurface = nullptr;
    wp_viewport *m_viewport = nullptr;
    wl_callback *m_frame = nullptr;
    Buffer *m_current = nullptr;
    QRectF m_geometry;
    QRect m_surfaceGeometry;
    bool m_mapped = false;
    bool m_waitingForRelease = false;
    bool m_needsAck = false;
    bool m_opaque = false;
    bool m_above = false;
};
} // namespace omaweb
