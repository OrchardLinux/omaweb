# Building and testing

Needs Qt 6.5 or newer (`qt6-base`, `qt6-declarative`), CMake, pkg-config and
`wpewebkit` 2.54 (which brings `wpe-platform-2.0`, EGL and GLib).

    cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ctest --test-dir build --output-on-failure

`OMAWEB_DATA_DIR=$PWD/data build/omaweb` runs it from the checkout.

Without WPE (macOS), `-DOMAWEB_BUILD_APP=OFF` builds only the core and its
tests.

`-DOMAWEB_DEVELOPER_BUILD=ON` builds in the test hooks: the control socket
(`--enable-control`, `--eval`, `--navigate`, `--info`), separate profiles
(`--profile`, `--no-remote`), cookie seeds (`--seed-cookies`) and the
`OMAWEB_*` engine switches used for measurements, and the test hooks CI's
pictures need (`OMAWEB_SCREENSHOT`, `OMAWEB_SCREENSHOT_DELAY`,
`OMAWEB_TEST_COLLAPSE`). Release packages never have them; without the
option those switches read as unset and the command-line options are
unknown.

Every build honours four supported overrides: `OMAWEB_CONFIG_DIR` and
`OMAWEB_DATA_DIR` (where settings and the browser's own data files live;
the unit tests and a checkout run use them), `OMAWEB_IDLE_TRIM_MINUTES`
(the default of `--idle-trim-minutes`) and `OMAWEB_RENDERER=software`
(Qt Quick's software renderer for displays without usable OpenGL ES).

## CI and the package

`pkgbuild/packages-recipe` is the recipe of OrchardLinux/packages'
`packages/omaweb`. CI (`.github/workflows/build.yml`) builds it from each
commit with that repository's builder (`ci/build-package`, the Arch Linux ARM
containers it uses) for aarch64 and armv7h, which runs the unit tests and
keeps the release packages as `omaweb-<arch>`. For aarch64 it then builds a
developer build too, installs it in a fresh container and starts it
headless (`ci/smoke-test`): any QML error fails, and pictures of the start
screen, a page with an alert and an iPad-sized page are kept as the run's
artifact. `OMAWEB_SCREENSHOT=FILE` (with `OMAWEB_SCREENSHOT_DELAY` seconds)
is what takes them. That developer build is kept as `omaweb-dev-aarch64`,
never as the package.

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

