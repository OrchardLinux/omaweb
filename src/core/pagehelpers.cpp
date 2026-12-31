#include "pagehelpers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QStandardPaths>
#include <QUrl>
#include <QXmlStreamReader>

#include <algorithm>

namespace omaweb {

QString certificateErrorCode(unsigned flags)
{
    // GTlsCertificateFlags: UNKNOWN_CA 1, BAD_IDENTITY 2, NOT_ACTIVATED 4,
    // EXPIRED 8, REVOKED 16, INSECURE 32, GENERIC_ERROR 64.
    if (flags & 16)
        return QStringLiteral("net::ERR_CERT_REVOKED");
    if (flags & (4 | 8))
        return QStringLiteral("net::ERR_CERT_DATE_INVALID");
    if (flags & 2)
        return QStringLiteral("net::ERR_CERT_COMMON_NAME_INVALID");
    if (flags & 1)
        return QStringLiteral("net::ERR_CERT_AUTHORITY_INVALID");
    if (flags & 32)
        return QStringLiteral("net::ERR_CERT_WEAK_SIGNATURE_ALGORITHM");
    return QStringLiteral("net::ERR_CERT_INVALID");
}

QString recentFilesPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/recently-used.xbel");
}

bool acceptsFile(const QStringList &accept, const QString &mimeType, const QString &fileName)
{
    if (accept.isEmpty())
        return true;
    const QString mime = mimeType.toLower();
    const QString name = fileName.toLower();
    for (const QString &raw : accept) {
        const QString pattern = raw.trimmed().toLower();
        if (pattern.isEmpty())
            continue;
        if (pattern.startsWith(QLatin1Char('.'))) {
            if (name.endsWith(pattern))
                return true;
        } else if (pattern.endsWith(QLatin1String("/*"))) {
            if (mime.startsWith(pattern.chopped(1)))
                return true;
        } else if (pattern == mime) {
            return true;
        }
    }
    return false;
}

QList<RecentFile> readRecentFiles(const QString &xbelPath, const QStringList &accept, int limit)
{
    QList<RecentFile> files;
    QFile file(xbelPath);
    if (!file.open(QIODevice::ReadOnly))
        return files;
    QXmlStreamReader xml(&file);
    RecentFile current;
    bool inBookmark = false;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            if (xml.name() == QLatin1String("bookmark")) {
                inBookmark = true;
                current = {};
                const QXmlStreamAttributes attributes = xml.attributes();
                const QUrl url(attributes.value(QLatin1String("href")).toString());
                if (url.isLocalFile())
                    current.path = url.toLocalFile();
                QString stamp = attributes.value(QLatin1String("modified")).toString();
                if (stamp.isEmpty())
                    stamp = attributes.value(QLatin1String("visited")).toString();
                current.modified = QDateTime::fromString(stamp, Qt::ISODateWithMs);
                if (!current.modified.isValid())
                    current.modified = QDateTime::fromString(stamp, Qt::ISODate);
            } else if (inBookmark && xml.name() == QLatin1String("mime-type")) {
                current.mimeType = xml.attributes().value(QLatin1String("type")).toString();
            }
        } else if (xml.isEndElement() && xml.name() == QLatin1String("bookmark")) {
            inBookmark = false;
            const QFileInfo info(current.path);
            if (!current.path.isEmpty() && info.isFile() && acceptsFile(accept, current.mimeType, info.fileName()))
                files.append(current);
        }
    }
    std::stable_sort(files.begin(), files.end(), [](const RecentFile &a, const RecentFile &b) { return a.modified > b.modified; });
    if (limit >= 0 && files.size() > limit)
        files.resize(limit);
    return files;
}

QString downloadPath(const QString &dir, const QString &suggestedName)
{
    QString name = suggestedName;
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    name = name.section(QLatin1Char('/'), -1).trimmed();
    while (name.startsWith(QLatin1Char('.')))
        name.remove(0, 1);
    name.remove(QChar(0));
    if (name.isEmpty())
        name = QStringLiteral("download");

    // "archive.tar.gz" keeps ".tar.gz" together.
    QString base = name, extension;
    static const QStringList doubled{QStringLiteral(".tar.gz"), QStringLiteral(".tar.xz"), QStringLiteral(".tar.bz2"), QStringLiteral(".tar.zst")};
    for (const QString &d : doubled) {
        if (name.endsWith(d, Qt::CaseInsensitive) && name.size() > d.size()) {
            base = name.chopped(d.size());
            extension = name.right(d.size());
            break;
        }
    }
    if (extension.isEmpty()) {
        const int dot = name.lastIndexOf(QLatin1Char('.'));
        if (dot > 0) {
            base = name.left(dot);
            extension = name.mid(dot);
        }
    }
    const QDir directory(dir);
    QString candidate = directory.filePath(name);
    for (int n = 1; QFileInfo::exists(candidate); ++n)
        candidate = directory.filePath(QStringLiteral("%1 (%2)%3").arg(base).arg(n).arg(extension));
    return candidate;
}

QString displayAddress(const QString &uri)
{
    if (uri.isEmpty() || uri == QLatin1String("about:blank"))
        return {};
    QString text = uri;
    for (const char *scheme : {"https://", "http://"}) {
        if (text.startsWith(QLatin1String(scheme), Qt::CaseInsensitive)) {
            text = text.mid(int(qstrlen(scheme)));
            break;
        }
    }
    if (text.startsWith(QLatin1String("www."), Qt::CaseInsensitive))
        text = text.mid(4);
    if (text.endsWith(QLatin1Char('/')) && text.indexOf(QLatin1Char('/')) == text.size() - 1)
        text.chop(1);
    return text;
}

bool isIpAddress(const QString &host)
{
    QString bare = host;
    if (bare.startsWith(QLatin1Char('[')) && bare.endsWith(QLatin1Char(']')))
        bare = bare.mid(1, bare.size() - 2);
    return !QHostAddress(bare).isNull();
}

QString fallbackRegistrableDomain(const QString &host)
{
    if (host.isEmpty() || isIpAddress(host))
        return host;
    const QStringList labels = host.split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if (labels.size() <= 2)
        return host;
    static const QStringList secondLevels{QStringLiteral("co"), QStringLiteral("com"), QStringLiteral("net"), QStringLiteral("org"),
        QStringLiteral("gov"), QStringLiteral("edu"), QStringLiteral("ac"), QStringLiteral("or"), QStringLiteral("ne"),
        QStringLiteral("go"), QStringLiteral("gob"), QStringLiteral("mil")};
    const int keep = labels.last().size() == 2 && secondLevels.contains(labels.at(labels.size() - 2).toLower()) ? 3 : 2;
    return labels.mid(labels.size() - keep).join(QLatin1Char('.'));
}

AddressParts splitDisplayAddress(const QString &display, const QString &registrableDomain)
{
    AddressParts parts;
    // Not a web address (file:///...): one piece.
    if (display.contains(QLatin1String("://"))) {
        parts.domain = display;
        return parts;
    }
    int hostEnd = display.size();
    if (display.startsWith(QLatin1Char('['))) {
        const int close = display.indexOf(QLatin1Char(']'));
        hostEnd = close >= 0 ? close + 1 : display.size();
    } else {
        for (const QChar c : {QLatin1Char('/'), QLatin1Char('?'), QLatin1Char('#'), QLatin1Char(':')}) {
            const int at = display.indexOf(c);
            if (at >= 0 && at < hostEnd)
                hostEnd = at;
        }
    }
    const QString host = display.left(hostEnd);
    parts.suffix = display.mid(hostEnd);
    const QString domain = registrableDomain.toLower();
    const int cut = host.size() - domain.size();
    if (!domain.isEmpty() && !isIpAddress(host) && cut > 0 && host.toLower().endsWith(domain) && host.at(cut - 1) == QLatin1Char('.')) {
        parts.prefix = host.left(cut);
        parts.domain = host.mid(cut);
    } else {
        parts.domain = host;
    }
    return parts;
}

NavigationSchemeAction classifyNavigationScheme(const QString &uri, bool userInitiated)
{
    const QString scheme = QUrl(uri).scheme().toLower();
    if (scheme.isEmpty()
        || scheme == QLatin1String("http")
        || scheme == QLatin1String("https")
        || scheme == QLatin1String("about")
        || scheme == QLatin1String("file")
        || scheme == QLatin1String("data")
        || scheme == QLatin1String("blob")
        || scheme == QLatin1String("javascript")
        || scheme == QLatin1String("view-source")
        || scheme == QLatin1String("resource")
        || scheme == QLatin1String("webkit")
        || scheme.startsWith(QLatin1String("webkit-"))) {
        return NavigationSchemeAction::AllowInWebView;
    }
    return userInitiated ? NavigationSchemeAction::OpenExternal : NavigationSchemeAction::Ignore;
}

QByteArray mobileUserAgent()
{
    // Linux + Mobile Safari-compatible UA: sites send their light mobile pages,
    // while avoiding an iPhone token that causes YouTube to serve FairPlay
    // DRM-only streams on Linux WPEWebKit.
    return QByteArrayLiteral("Mozilla/5.0 (Linux; Android 14; Mobile) AppleWebKit/605.1.15 "
                             "(KHTML, like Gecko) Version/18.6 Mobile Safari/605.1.15");
}

QByteArray desktopUserAgent()
{
    // A Safari-compatible Linux user agent string. YouTube treats WPE 2.54's own
    // Version/60.5, and any ARM Linux machine name, as a TV browser; a
    // macOS or Chrome string fails its playback attestation.
    return QByteArrayLiteral("Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/605.1.15 "
                             "(KHTML, like Gecko) Version/18.6 Safari/605.1.15");
}

} // namespace omaweb
