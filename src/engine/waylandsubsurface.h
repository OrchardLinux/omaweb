#pragma once

#include <wpe/wpe-platform.h>

#include <QObject>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QSocketNotifier>
#include <QTimer>
#include <memory>
#include <optional>

class QQuickWindow;
struct wl_buffer;
struct wl_callback;
struct wl_compositor;
struct wl_display;
struct wl_subcompositor;
struct wl_subsurface;
struct wl_surface;
struct wp_linux_drm_syncobj_manager_v1;
struct wp_linux_drm_syncobj_surface_v1;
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
    bool hasExplicitSync() const { return syncobj && drmFd >= 0; }
    WPEDRMDevice *device = nullptr;
    WPEBufferFormats *formats = nullptr;

private:
    friend class WaylandSubsurface;
    wl_buffer *importBuffer(WPEBufferDMABuf *) const;
    // Format, modifier and plane count the compositor refused once: never
    // asked again, those frames take the Qt path at once.
    mutable QSet<QByteArray> failedImports;
    wl_display *display = nullptr; // Qt owns the connection
    wl_compositor *compositor = nullptr;
    wl_subcompositor *subcompositor = nullptr;
    zwp_linux_dmabuf_v1 *dmabuf = nullptr;
    wp_linux_drm_syncobj_manager_v1 *syncobj = nullptr;
    int drmFd = -1;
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
    // Submitted: the compositor shows it, acknowledged on its frame callback.
    // Hidden: nothing is on screen, acknowledged at once. Failed: nothing was
    // submitted or acknowledged; the caller shows the frame another way.
    enum class Present { Submitted, Hidden, Failed };
    Present present(WPEBufferDMABuf *, const WPERectangle *, guint, bool opaque);

private:
    struct Buffer;
    void map();
    void unmap();
    void updateGeometry();
    void applyViewport();
    void setOpaqueRegion();
    void stack();
    // False when the frame could not be submitted (nothing committed).
    bool attach(const WPERectangle *, guint);
    void waitForFence(int fd);
    void dropFence();
    void finishFrame(std::optional<uint32_t> timestamp = std::nullopt);
    void retireBuffer();

    WaylandDisplay &m_display;
    WPEView *m_view;
    QPointer<QQuickWindow> m_window;
    QMetaObject::Connection m_created, m_destroyed;
    wl_surface *m_parent = nullptr;
    wl_surface *m_surface = nullptr;
    wl_subsurface *m_subsurface = nullptr;
    wp_linux_drm_syncobj_surface_v1 *m_syncSurface = nullptr;
    bool m_syncFailed = false;
    wp_viewport *m_viewport = nullptr;
    wl_callback *m_frame = nullptr;
    Buffer *m_current = nullptr;
    QRectF m_geometry;
    QRect m_surfaceGeometry;
    // The size of the frame on the surface, in buffer pixels.
    QSize m_bufferSize;
    bool m_mapped = false;
    bool m_waitingForRelease = false;
    bool m_needsAck = false;
    bool m_opaque = false;
    bool m_above = false;
    // The implicit-sync path waits for WebKit's rendering fence without
    // blocking: the frame is attached when the fence signals, or given up
    // after a second.
    std::unique_ptr<QSocketNotifier> m_fenceWait;
    QTimer m_fenceDeadline;
};
} // namespace omaweb
