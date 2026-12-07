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

} // namespace omaweb
