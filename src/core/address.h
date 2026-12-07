// What the address field and the command line turn into a page address.
// The rules are Berkay Kösebay's, from Omarchy Web (omarchy-a#193).
#pragma once

#include <QString>

namespace omaweb {

// DuckDuckGo's HTML results page: no script-heavy app, results in seconds on
// a weak phone.
inline constexpr char searchPrefix[] = "https://html.duckduckgo.com/html/?q=";

// The address to load for what the user typed: a URL as typed (http, https,
// file, about), an absolute path as a file URL, a host name (with or without
// a port and path) as https (http for localhost), and anything else as a
// search. Empty or blank text gives an empty string.
QString addressToUri(const QString &text);

// The host whose site settings apply to a page address: the lowercased host
// name, without a trailing dot, of an http or https address; empty for any
// other address.
QString siteHost(const QString &uri);

// A query string encoded like Python's urllib.parse.quote_plus: unreserved
// characters stay, spaces become '+', everything else is %-encoded UTF-8.
QString quotePlus(const QString &text);

} // namespace omaweb
