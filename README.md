# Omaweb

Adapted from Berkay Kösebay's ([brkosebay](https://github.com/brkosebay)) Python prototype, Omarchy Web.

A small touch browser for Omarchy A, on Qt Quick and WPE WebKit. One page
per window, an address field that searches with DuckDuckGo's HTML results,
a content filter, JavaScript switched per site, media only after a tap, a
mobile user agent, one browser process that later launches hand their link
to, and a stay-warm mode for quick opens on phones and tablets.

Its dependencies are Qt 6 and Arch Linux ARM's stock `wpewebkit` (2.54,
aarch64 and armv7h): no GTK and no desktop-environment libraries.

**State:** engine groundwork. The bar on top of the page is a placeholder
for exercising the engine (`qml/PlaceholderBar.qml`); the designed UI
replaces it. Nothing here has run on a device yet; see "Not yet tested".

## Credits

The browser's features and their behaviour come from Berkay Kösebay's
Omarchy Web (OrchardLinux/omarchy-a#193), a GTK/WebKitGTK browser he wrote
and measured on the iPhone 5: the AdAway-derived content filter, its
regeneration tool and its compiled-filter cache; per-site JavaScript kept
in `~/.config/…/javascript-off`; the address rules and DuckDuckGo HTML
search; the mobile user agent; media only after a tap; no page cache on
1 GiB devices; single instance; resident mode with idle and memory-pressure
trim. The data and the tool are his files (git author on that commit); the
C++ here carries his design over to Qt and WPE. The filter list's own
sources are credited in [data/README.md](data/README.md).

The WPE Platform glue follows the structure of WebKit's own Qt 6 port
(`Source/WebKit/UIProcess/API/wpe/qt6`, Igalia, BSD-2-Clause), which Arch
does not build.

## How it is put together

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

## Features

* **Address field:** a URL as typed; an absolute path as a file; a host
  name (with port or path) as https (http for localhost); anything else
  searches DuckDuckGo's HTML results.
* **Content filter:** the shipped list (`data/rules.json`) is compiled by
  WebKit once and kept in `~/.cache/omaweb/filters` under its SHA-256; later
  starts load it from there. Older compiled lists are removed. Exact page
  hosts in `~/.config/omaweb/filter-allowlist` are not filtered.
* **JavaScript per site:** the switch turns JavaScript off for the current
  host and reloads; the list is `~/.config/omaweb/javascript-off`. The
  setting is applied from the main response, before the page parses.
* **Media after a tap**, **mobile user agent**, **no page cache** on
  devices with 1 GiB of RAM or less (and while any site has JavaScript off).
* **One browser process:** `omaweb URL` in a session that already runs
  omaweb opens the URL there (`$XDG_RUNTIME_DIR/omaweb.socket`) and exits.
  `--new-window URL` opens another window.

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

## Build

Needs Qt 6.5 or newer (`qt6-base`, `qt6-declarative`), CMake, pkg-config and
`wpewebkit` 2.54 (which brings `wpe-platform-2.0`, EGL and GLib).

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure

`OMAWEB_DATA_DIR=$PWD/data build/omaweb` runs it from the checkout.

Without WPE (macOS, CI without wpewebkit), `-DOMAWEB_BUILD_APP=OFF` builds
only the core and its tests.

## Tests

The unit tests need no device and no display: address and search parsing,
site hosts, the JavaScript list (including concurrent edits), the content
filter's compile-once/load-from-cache plan (against an in-memory stand-in
for WebKit's store), the command line and resident defaults, the idle and
memory-pressure trim, single-instance forwarding (including a stale socket
from a crashed browser) and the shipped filter data.

## Not yet tested

Everything that needs WPE WebKit at run time: the browser has been written
against the 2.54 headers and GIR, not yet run. On a device, check first:
frames on both paths, the DMA-BUF orientation, touch scrolling and taps,
the on-screen keyboard in web forms, resizing and rotation, and the filter's
first compile time on a 32-bit board.

## Packaging

`pkgbuild/PKGBUILD` builds the package from this checkout; the recipe for
OrchardLinux/packages is drafted in `pkgbuild/packages-recipe/`.

## License

GPL-2.0-or-later, the license of Omarchy A, where Berkay's browser was
contributed. The filter list is CC BY 3.0 (data/README.md).
