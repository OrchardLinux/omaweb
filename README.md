# Omaweb

An ultra-lightweight web browser for Omarchy A's low-spec devices: the
32-bit iPhones and iPads with 1 GB of RAM or less, where Firefox is too
heavy to be usable. It is a crutch for those boards, not a replacement
for Firefox and not meant to become the standard browser.

To stay light it does as little as possible: one page per window, no tabs,
bookmarks or history; ads and trackers blocked; JavaScript switchable per
site; videos only after a tap; search through DuckDuckGo's plain HTML page.
It runs on Qt and Arch Linux ARM's stock WPE WebKit, with no GTK and no
desktop-environment libraries.

Adapted from Berkay Kösebay's ([brkosebay](https://github.com/brkosebay))
Python prototype, Omarchy Web (OrchardLinux/omarchy-a#193), which he built
and measured on the iPhone 5. The ad and tracker list comes from AdAway
(CC BY 3.0, see data/README.md).

**State:** the designed interface and every pop-up are in; CI builds the
package for aarch64 and armv7h and starts it headless on the software path.
Not yet tried on a device.

- How it works: [docs/engine.md](docs/engine.md)
- Building and testing: [docs/development.md](docs/development.md)

MIT. The AdAway-derived list in data/ is CC BY 3.0.
