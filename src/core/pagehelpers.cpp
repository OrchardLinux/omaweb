#include "pagehelpers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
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

} // namespace omaweb
