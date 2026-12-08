// Built with -DOMAWEB_WAYLAND_SUBSURFACE=OFF: no Qt private API, no
// subsurface. The probe always fails, so pages use Qt textures and nothing
// below is ever called.
#include "waylandsubsurface.h"

namespace omaweb {

std::unique_ptr<WaylandDisplay> WaylandDisplay::probe() { return nullptr; }
WaylandDisplay::~WaylandDisplay() = default;

WaylandSubsurface::WaylandSubsurface(WaylandDisplay &display, WPEView *view)
    : m_display(display)
    , m_view(view)
{
}
WaylandSubsurface::~WaylandSubsurface() = default;
void WaylandSubsurface::setWindow(QQuickWindow *) { }
void WaylandSubsurface::setGeometry(const QRectF &) { }
void WaylandSubsurface::setMapped(bool) { }
void WaylandSubsurface::setAbove(bool) { }
void WaylandSubsurface::clear() { }
WaylandSubsurface::Present WaylandSubsurface::present(WPEBufferDMABuf *, const WPERectangle *, guint, bool) { return Present::Failed; }

} // namespace omaweb
