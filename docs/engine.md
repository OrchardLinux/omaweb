# How Omaweb is put together

```
qml/BrowserWindow.qml    a window: page, bar, error page, download row, pop-ups
qml/BrowserBar.qml       the bar (bottom on phones, top on iPads)
qml/Popups.qml           menus and dialogs WebKit asks for   (expose.pen, "Omaweb")
src/theme.*              the Omarchy theme's colours (colors.toml)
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

* **Wayland subsurface (opt-in, `-DOMAWEB_WAYLAND_SUBSURFACE=ON`):** on
  Wayland with a usable DRM render node, linux-dmabuf
  v3+, viewporter and compositor v4+, WPE renders into GPU buffers while Qt
  draws the chrome in software. Each new pool buffer is imported once.
  A child surface takes the page damage in buffer pixels and uses a viewport
  in logical coordinates. A frame callback paces WebKit. The current buffer
  stays available across hide/show and earlier buffers return to WPE after
  compositor release. Qt handles input and draws overlays above the page.
* With OpenGL ES, Omaweb asks Qt's EGL display for the DRM device and
  the DMA-BUF formats and modifiers it supports. Omaweb gives WebKit
  those details and keeps the EGL handle in Qt. If WPE 2.54 caches that
  handle, it calls `eglTerminate` when it releases the display. QtWayland
  then fails to open the next window. On a texture cache miss, the render
  thread imports the DMA-BUF planes into the current EGL display, binds
  the image with `glEGLImageTargetTexture2DOES` and releases the image.
  The texture keeps the storage without a pixel copy.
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

The Wayland path is off by default: `-DOMAWEB_WAYLAND_SUBSURFACE=ON` builds
it in, until measurements show a gain on the weakest devices. It needs Qt's
private Wayland client API, so such a browser has to be rebuilt for each Qt
release. Built in, a fresh process probes it; `OMAWEB_RENDERER=opengl` (in
developer builds also `OMAWEB_WAYLAND_SUBSURFACE=0`) uses Qt textures. A
frame the subsurface cannot take goes the Qt way.
Screenshot captures also use Qt presentation. Explicit `OMAWEB_RENDERER=software`
or `QT_QUICK_BACKEND=software` selects the shared-memory path. With control
enabled, `--info` reports `waylandSubsurface` for the currently displayed frame.

On devices with one or two online cores Omaweb defaults `WEBKIT_SKIA_ENABLE_DDL`
to `0` (developer builds: `OMAWEB_SKIA_DDL_AUTO=1` keeps WebKit's
default). An explicit `WEBKIT_SKIA_ENABLE_DDL` always wins.

### Input

Touch points go to WebKit one by one with their own state (down, move,
up, cancel); WebKit delivers them to the page as touch events and turns
unconsumed ones into taps and scrolls with WPE's gesture controller. Mouse,
wheel, hover and keys (xkb keysyms from Qt's native key) are forwarded too.
Text input uses Qt's input method: when the page focuses an editable field,
the view asks Qt for the on-screen keyboard and passes the caret, the
surrounding text and the field's purpose (URL, e-mail, number, password)
on; committed text, preedit and deletions go back to WebKit.
Every tap or click while a field has the focus asks for the keyboard
again, so a field the page focused by itself, or one whose keyboard was
closed, brings it back when tapped.

The pages' clipboard is Qt's, so the system's (`wpeclipboard.cpp`): text,
HTML, links and images go both ways between pages and other apps.

### The WebView contract

Properties: `url`, `title`, `siteHost`, `loading`, `progress`, `canGoBack`,
`canGoForward`, `javascriptEnabled`, `filterActive`, `renderPath`,
`renderProblem`, `trimmed`, `ready`. Methods: `openAddress(text)`,
`load(uri)`, `goBack()`, `goForward()`, `reload()`, `stop()`,
`reloadOrStop()`, `toggleJavaScript()`, `trimWebProcess()`, `restore()`.
Signals: `loadFailed(uri, message)`, `webProcessTerminated()`.

### Resident mode

Without an address, `omaweb --daemon` and `omaweb --hidden` start a Qt GUI
application with a private socket. Use `--ping` to check the listener and
`--quit` to stop it. A normal launch, a positional address, `--open URL`
or `--new-window` loads the private library `libomaweb_ui.so` in the
`omaweb/` subdirectory of the library directory. The browser prepares
cookies and the content filter while QML creates the window. The WPE
display waits for Qt's renderer. Once the window opens, the readiness
check includes the filter, any developer cookie seeds and the page load.

With `--resident` or an empty `~/.config/omaweb/resident` file, closing
the main window hides it. Reopen it before the timer expires to reuse
the window. Once all windows stay hidden for one minute on devices with
at most 2 GiB of RAM, or five minutes otherwise, Omaweb keeps the main
address in memory and drops the windows, QML engine and WebKit session.
A new address takes priority on reopen. The browser can lose history,
form data and session cookies. Persistent cookies and site data on disk
stay in the profile. The private library stays loaded because QML and
WebKit register types for the life of the process.

Omaweb sets up the Qt Quick renderer and optional Wayland bindings once.
It makes each session's WPE display primary before its first page, even
if the compositor still holds an old buffer. The subsurface clock sleeps
while all windows are hidden. Omaweb joins the clock thread before it
releases the context. Qt keeps its connection and EGL display.

Use `--idle-trim-minutes N` to set the delay. Zero disables the timer.
A GLib low memory warning still requests an immediate trim. Omaweb waits
for downloads and codec installation to finish. Showing any window
cancels a pending trim.

### Small devices

On devices with at most 1 GiB of RAM, Omaweb asks WebKit to check memory
every five seconds. It uses 384 MiB for web content and 64 MiB for the
network process to calculate when to free memory. The GL texture cache
keeps up to four imports and drops old sizes on a miss. The window can
release its scene graph when it hides.

On these devices with one or two cores, Omaweb starts one CPU painting
worker. It sets the number of garbage collection markers to the number
of online cores. Explicit WebKit and JavaScriptCore settings take priority.
WebKit throttles timers and suspends CSS animations on hidden pages.
Omaweb turns off Speculation Rules prefetch and keeps ordinary resource
preload, video and WebGL.

### Pop-ups

WebKit's WPE port draws no dialogs. Each request is kept, with a
reference, until the interface answers it through `WebView`:

| Page asks for | WebKit signal | Answer |
|---|---|---|
| `<select>` list | `show-option-menu` | `chooseOption`, `closeOptionMenu`; WebKit's `close` closes it too |
| `alert`/`confirm`/`prompt`, leave this page | `script-dialog` | `answerScriptDialog` (`webkit_script_dialog_confirm_set_confirmed`, `_prompt_set_text`, `_close`) |
| HTTP sign-in | `authenticate` | `authenticate` (a session-only `WebKitCredential`), `cancelAuthentication` |
| certificate it cannot verify | `load-failed-with-tls-errors` | the error page: `continueAnyway` (`webkit_network_session_allow_tls_certificate_for_host`), `leaveErrorPage` |
| `<input type=file>` | `run-file-chooser` | `chooseFiles` / `cancelFileChooser`; recent files from `recently-used.xbel` |
| location, notifications, camera, microphone | `permission-request`, `query-permission-state` | `answerPermission`, kept per site in `~/.config/omaweb/permissions` |
| a notification | `show-notification` | sent to the shell's notification centre over D-Bus |
| a download | the session's `download-started`, unsupported types | the download row; files go to `~/Downloads` |
| a cookie | the session's cookie manager | kept across launches in `~/.local/share/omaweb/cookies.sqlite` |
| long press on a link or image | `context-menu` (a long press sends WebKit a secondary click) | `load`, `copyText`, `copyImage`, `saveUri` |

A `<select multiple>` is drawn by WebKit inside the page as a list box and
never asks; the menu's several-choice mode (with Done) is there for when it
does.
