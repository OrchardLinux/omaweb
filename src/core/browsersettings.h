// Browser-wide choices the user makes in the page options menu, kept as small
// files in the configuration directory like the resident marker.
#pragma once

#include "siteprefs.h"

#include <QString>

#include <optional>

namespace omaweb {

// The browser's default for desktop pages ("desktop-pages": "on" or "off",
// written by hand; the page options menu chooses per site, see DesktopPagesPrefs).
// Unset (no file): mobile pages, see BrowserEngine::desktopPagesDefault.
std::optional<bool> desktopPagesSetting(const QString &directory = configDir());

// WebGPU (experimental): off, with no hidden switch, until the page options
// menu has a designed row for it.
bool webGPUSetting(const QString &directory = configDir());
bool setWebGPUSetting(bool enabled, const QString &directory = configDir());

} // namespace omaweb
