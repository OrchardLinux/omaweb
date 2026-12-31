// Small decisions behind Omaweb's pop-ups that need no WebKit: the code a
// certificate error page shows, the recent files a file picker offers, the
// name a download is saved under and the address shown in the bar.
#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

namespace omaweb {

// The short code for GLib's GTlsCertificateFlags (the values are GLib's,
// fixed by its ABI), the most telling flag first, in the form other
// browsers show: "net::ERR_CERT_DATE_INVALID".
QString certificateErrorCode(unsigned flags);

struct RecentFile
{
    QString path;
    QString mimeType;
    QDateTime modified;
};

// Recently used files from an XBEL file (GTK's recently-used.xbel, which the
// launcher's RECENT FILES list reads too), newest first, only local files
// that still exist and match accept, at most limit of them.
QList<RecentFile> readRecentFiles(const QString &xbelPath, const QStringList &accept, int limit = 3);

// ~/.local/share/recently-used.xbel (XDG_DATA_HOME).
QString recentFilesPath();

// Whether a file of this MIME type and name is one an <input accept="...">
// asks for: MIME types ("image/png"), groups ("image/*") or extensions
// (".pdf"). An empty list accepts everything.
bool acceptsFile(const QStringList &accept, const QString &mimeType, const QString &fileName);

// Where a download goes: the suggested name made safe (no directories, no
// hidden names), in dir, with " (1)", " (2)" ... before the extension when a
// file of that name exists.
QString downloadPath(const QString &dir, const QString &suggestedName);

// The address as the bar shows it while not editing: no scheme, no "www.",
// no trailing slash on a bare host. about:blank shows as nothing.
QString displayAddress(const QString &uri);

// The bar's address in pieces, for the collapse into the strip: what goes
// (prefix: subdomains; suffix: port, path, query) and what stays (domain:
// the registrable domain, or the whole host for an IP address, localhost
// or a non-web address). prefix + domain + suffix is always the display
// text, so the pieces animate without any text being swapped.
struct AddressParts
{
    QString prefix;
    QString domain;
    QString suffix;
};

// registrableDomain is the host's registrable domain ("example.co.uk"),
// from the public-suffix list where there is one (fallbackRegistrableDomain
// otherwise); empty keeps the whole host.
AddressParts splitDisplayAddress(const QString &display, const QString &registrableDomain);

// Without the public-suffix list: the last two labels, three under a
// common second level of a two-letter country (co.uk, com.au, ac.jp ...);
// an IP address or a one-label host as it is.
QString fallbackRegistrableDomain(const QString &host);

bool isIpAddress(const QString &host);

enum class NavigationSchemeAction {
    AllowInWebView,
    OpenExternal,
    Ignore,
};

// Decide how a navigation URI's scheme should be handled:
// - Web and WebKit-internal schemes (http, https, about, file, data, blob,
//   javascript, webkit-pdfjs-viewer, ...) load inside the WebView as usual.
// - External schemes (mailto:, tel:, twitter://, itms-apps://, ...) are handed
//   to the system when user-initiated (a tap/click), and ignored otherwise so
//   pages that auto-redirect to an app link stay on their web fallback.
NavigationSchemeAction classifyNavigationScheme(const QString &uri, bool userInitiated);

// Optional video packages missing from a GStreamer plugin directory.
// libgstlibav.so provides avdec_aac, satisfying AAC decode even when
// libgstfdkaac.so from gst-plugins-bad is absent.
QStringList missingMediaPackagesIn(const QString &pluginDir);

} // namespace omaweb
