// The clipboard WebKit gives its pages (copy, cut, paste, navigator.clipboard),
// on top of Qt's. Without one from the display, WPE Platform makes a
// WPEClipboard that lives inside this process only: text copied in another
// app could not be pasted into a page, nor a page's text anywhere else.
#pragma once

#include <wpe/wpe-platform.h>

namespace omaweb {

// A new clipboard for the display (transfer full). Used on the GUI thread
// only, like the QClipboard behind it.
WPEClipboard *createClipboard(WPEDisplay *display);

} // namespace omaweb
