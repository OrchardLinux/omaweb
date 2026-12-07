# Building and testing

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

