# How Omaweb is put together

```
qml/BrowserWindow.qml    a window: bar + WebView            (UI)
qml/PlaceholderBar.qml   placeholder bar                    (UI, replaced)
src/engine/webview.*     WebView, the Qt Quick item         (contract for the UI)
src/engine/wpeplatform.* WPE Platform display/view/IME for Qt
src/engine/browserengine.* shared WebKit context, session, filter
src/engine/webkitfilterstore.* compiled-filter cache on WebKit's store
src/core/*               everything decided without WebKit  (unit tested)
src/app.*, src/main.cpp  windows, command line, resident mode
```

### Frames: WPE Platform, no Qt module needed

WPE WebKit 2.54 renders through *WPE Platform* (`wpe-platform-2.0`), a set
of GObject classes an embedder can subclass. Omaweb ships its own platform
(`src/engine/wpeplatform.cpp`): a `WPEDisplay`, `WPEToplevel`, `WPEView`
and `WPEInputMethodContext` whose `render_buffer` hands every frame to the
`WebView` item.

* **GPU path (Qt Quick on OpenGL ES):** the display gives WebKit Qt's
  `EGLDisplay` and the DRM device behind it (`EGL_EXT_device_query`), so the
  page process renders into DMA-BUFs. Each frame arrives as a
  `WPEBufferDMABuf`, is imported once as an `EGLImage` (WPE caches it per
  buffer) and bound to the item's texture with `glEGLImageTargetTexture2DOES`.
  No pixel is copied.
* **Software path (Qt Quick's software renderer):** the display has no EGL
  and no DRM device, so WebKit uses shared memory, and the page process is
  told to paint with Skia on the CPU (`WEBKIT_SKIA_ENABLE_CPU_RENDERING=1`).
  Each frame arrives as a `WPEBufferSHM`; the item wraps that memory in a
  `QImage` without copying and paints it with `QPainter` in horizontal
  tiles, repainting only the tiles inside WebKit's damage rectangles.
* **Mixed cases** (shared memory with an OpenGL Qt, or a DMA-BUF with the
  software renderer) still show the page but copy every frame; the item
  reports them in `renderPath` (`mixed-…`) with the reason in
  `renderProblem`, and logs it once.

The renderer is chosen at start: OpenGL by default, software with
`OMAWEB_RENDERER=software` or `QT_QUICK_BACKEND=software`.

### Input

Touch points go to WebKit one by one with their own state (down, move,
up, cancel); WebKit delivers them to the page as touch events and turns
unconsumed ones into taps and scrolls with WPE's gesture controller. Mouse,
wheel, hover and keys (xkb keysyms from Qt's native key) are forwarded too.
Text input uses Qt's input method: when the page focuses an editable field,
the view asks Qt for the on-screen keyboard and passes the caret, the
surrounding text and the field's purpose (URL, e-mail, number, password)
on; committed text, preedit and deletions go back to WebKit.

### The WebView contract

Properties: `url`, `title`, `siteHost`, `loading`, `progress`, `canGoBack`,
`canGoForward`, `javascriptEnabled`, `filterActive`, `renderPath`,
`renderProblem`, `trimmed`, `ready`. Methods: `openAddress(text)`,
`load(uri)`, `goBack()`, `goForward()`, `reload()`, `stop()`,
`reloadOrStop()`, `toggleJavaScript()`, `trimWebProcess()`, `restore()`.
Signals: `loadFailed(uri, message)`, `webProcessTerminated()`.

### Resident mode

`omaweb --resident URL` (or `OMAWEB_RESIDENT=1`, or an empty
`~/.config/omaweb/resident`) makes closing the main window hide it; the next
open is immediate. While every window is hidden, the page process is
stopped after five minutes (`--idle-trim-minutes N`, 0 = never) or at once
on a low-memory warning (GLib's memory monitor). Opening again reloads the
last page. `omaweb --daemon` starts hidden with the network session and the
content filter ready; the page process starts with the first window shown,
because it needs Qt's renderer to choose between the GPU and the software
path. `omaweb --ping` exits 0 when a browser is ready, `omaweb --quit` ends it.

