// Omaweb's own WPE Platform: a WPEDisplay, WPEToplevel, WPEView and
// WPEInputMethodContext that hand WebKit's frames and input-method requests
// to a Qt Quick item instead of to Wayland or DRM.
//
// WPE WebKit 2.54 (Arch Linux ARM's wpewebkit) renders through "WPE
// Platform" (wpe-platform-2.0). A platform is a set of GObject subclasses;
// WebKit calls WPEViewClass::render_buffer with every new frame as a
// WPEBuffer: a WPEBufferDMABuf when the page is drawn on the GPU, a
// WPEBufferSHM when it is drawn into shared memory
// (wpe-platform/wpe/WPEView.h, WPEBuffer.h, WPEBufferDMABuf.h,
// WPEBufferSHM.h). Which of the two WebKit uses follows from the display:
// with a DRM device (WPEDisplayClass::get_drm_device) the web process may
// render with the GPU into DMA-BUFs; without one it only has shared memory
// (WebKit's WebProcessPoolGLib.cpp and AcceleratedSurface.cpp).
//
// The structure follows WebKit's own Qt 6 platform (Source/WebKit/UIProcess/
// API/wpe/qt6/WPEDisplayQtQuick.cpp, WPEViewQtQuick.cpp, Igalia, BSD-2), which
// Arch does not build; this is a separate implementation that also covers
// the software renderer, damage, scale, touch points and the input method.
#pragma once

#include <wpe/wpe-platform.h>

#include <QString>

#include <optional>

class QScreen;

namespace omaweb {

class WaylandDisplay;

enum class RenderMode {
    WaylandSubsurface, // WPE renders DMA-BUFs, Qt paints the chrome in software
    OpenGL,   // Qt Quick renders with OpenGL ES: frames arrive as DMA-BUFs
    Software, // Qt Quick's software renderer: frames arrive in shared memory
};

// The Qt side of one WPEView. All calls come on the GUI thread (WebKit runs
// on the GLib main context, which Qt's event loop dispatches).
class ViewSink
{
public:
    virtual ~ViewSink() = default;

    // A new frame. damage is in buffer pixels (n == 0: everything changed).
    // Return true to take the buffer: the sink then calls bufferRendered()
    // once it is on screen and bufferReleased() when it stops showing it.
    virtual bool renderBuffer(WPEBuffer *buffer, const WPERectangle *damage, guint nDamage) = 0;
    virtual void setCursorName(const char *name) { Q_UNUSED(name); }
    // The page asks for fullscreen (a video's button) or to leave it.
    // Returns false when the window cannot change.
    virtual bool setFullscreen(bool fullscreen) { Q_UNUSED(fullscreen); return false; }

    // The page's editable element gained or lost the input focus, moved its
    // caret, or changed the text around it (input method support).
    virtual void imeFocusIn(WPEInputMethodContext *context) = 0;
    virtual void imeFocusOut(WPEInputMethodContext *context) = 0;
    virtual void imeCursorArea(int x, int y, int width, int height) = 0;
    virtual void imeSurrounding(const QString &text, int cursor, int anchor) = 0;
    virtual void imeReset() = 0;
};

// In OpenGL mode borrow Qt's EGLDisplay only to discover capabilities.
// WPEDisplay must never take ownership of it.
// Returns nullptr and sets error when the display cannot be used.
WPEDisplay *createDisplay(RenderMode mode, void *eglDisplay, WaylandDisplay *, QString *error);

// Import into the current Qt context's bound GL_TEXTURE_2D.
bool bindDmaBuf(WPEBufferDMABuf *buffer, QString *problem);

// Queue the producer fence on the current render context before sampling.
bool waitForRenderingFence(WPEBuffer *buffer, bool allowEglWait = true);

// Suspend ticks while all windows are hidden. Join the worker before
// releasing the context, even if a compositor still holds a view.
void setScreenVisible(WPEDisplay *, bool visible);
void stopScreenClock(WPEDisplay *);

// Balance frame requests with their Wayland timestamp, or nullopt if cancelled.
// Frame callbacks pace WebKit, tracked per view (any distinct pointer).
void screenFrameRequested(WPEDisplay *, const void *view);
void screenFrameFinished(WPEDisplay *, const void *view, std::optional<uint32_t> timestamp);
// The window moved to another screen, or its screen changed (rotation, mode).
void updateScreen(WPEDisplay *, const QScreen &);

// A native fence for the GPU work submitted so far on the current context
// (the frame that sampled WebKit's buffers), or -1 without fence support.
int createReleaseFence();

RenderMode displayMode(WPEDisplay *display);
// Whether WebKit was given a DRM device (and so can send DMA-BUFs), and if
// not, why not.
bool displayHasDrmDevice(WPEDisplay *display);
QString displayDrmProblem(WPEDisplay *display);

bool viewIsOpaque(WPEView *view);
void setViewSink(WPEView *view, ViewSink *sink);

// The toplevel side: size in logical pixels, scale = device pixel ratio.
void resizeView(WPEView *view, int width, int height);
void setViewScale(WPEView *view, double scale);
void setViewActive(WPEView *view, bool active);

// Input method results, from Qt to WebKit.
void imeCommit(WPEInputMethodContext *context, const QString &text);
void imeSetPreedit(WPEInputMethodContext *context, const QString &text, int cursor);
void imeDeleteSurrounding(WPEInputMethodContext *context, int offset, int count);

} // namespace omaweb
