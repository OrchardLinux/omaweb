#include "address.h"

#include <QDir>
#include <QUrl>

namespace omaweb {

namespace {

bool startsWithAny(const QString &text, std::initializer_list<const char *> prefixes)
{
    for (const char *prefix : prefixes) {
        if (text.startsWith(QLatin1String(prefix), Qt::CaseInsensitive))
            return true;
    }
    return false;
}

struct Authority {
    QString host;
    bool hasPort = false;
    bool valid = true;
};

// The host and port of "//" + text, the way Python's urlsplit reads them:
// the authority ends at the first '/', '?' or '#'; user information ends at
// the last '@'; an IPv6 literal is bracketed; the port must be decimal and
// at most 65535 (an empty port counts as none).
Authority parseAuthority(const QString &text)
{
    Authority result;
    qsizetype end = text.size();
    for (QChar stop : {QLatin1Char('/'), QLatin1Char('?'), QLatin1Char('#')}) {
        const qsizetype index = text.indexOf(stop);
        if (index >= 0 && index < end)
            end = index;
    }
    QString authority = text.left(end);
    const qsizetype at = authority.lastIndexOf(QLatin1Char('@'));
    if (at >= 0)
        authority = authority.mid(at + 1);

    QString port;
    if (authority.startsWith(QLatin1Char('['))) {
        const qsizetype close = authority.indexOf(QLatin1Char(']'));
        if (close < 0) {
            result.valid = false;
            return result;
        }
        result.host = authority.mid(1, close - 1);
        const QString rest = authority.mid(close + 1);
        if (rest.startsWith(QLatin1Char(':')))
            port = rest.mid(1);
        else if (!rest.isEmpty()) {
            result.valid = false;
            return result;
        }
    } else {
        const qsizetype colon = authority.indexOf(QLatin1Char(':'));
        result.host = colon >= 0 ? authority.left(colon) : authority;
        if (colon >= 0)
            port = authority.mid(colon + 1);
    }
    result.host = result.host.toLower();

    if (!port.isEmpty()) {
        bool ok = false;
        for (QChar c : port) {
            if (c < QLatin1Char('0') || c > QLatin1Char('9')) {
                result.valid = false;
                return result;
            }
        }
        const uint value = port.toUInt(&ok);
        if (!ok || value > 65535) {
            result.valid = false;
            return result;
        }
        result.hasPort = true;
    }
    return result;
}

} // namespace

QString quotePlus(const QString &text)
{
    QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(text));
    encoded.replace(QLatin1String("%20"), QLatin1String("+"));
    return encoded;
}

QString addressToUri(const QString &input)
{
    const QString text = input.trimmed();
    if (text.isEmpty())
        return {};
    if (text.startsWith(QLatin1Char('/')))
        return QUrl::fromLocalFile(QDir::cleanPath(text)).toString(QUrl::FullyEncoded);
    if (startsWithAny(text, {"https://", "http://", "file://", "about:"}))
        return text;

    bool hasSpace = false;
    for (QChar c : text) {
        if (c.isSpace()) {
            hasSpace = true;
            break;
        }
    }
    if (!hasSpace) {
        const Authority authority = parseAuthority(text);
        const QString &host = authority.host;
        if (authority.valid && !host.isEmpty()
            && (host.contains(QLatin1Char('.')) || host.contains(QLatin1Char(':'))
                || host == QLatin1String("localhost") || authority.hasPort)) {
            const bool local = host == QLatin1String("localhost") || host == QLatin1String("127.0.0.1")
                || host == QLatin1String("::1");
            return QLatin1String(local ? "http://" : "https://") + text;
        }
    }
    return QLatin1String(searchPrefix) + quotePlus(text);
}

QString siteHost(const QString &uri)
{
    const QUrl url(uri, QUrl::StrictMode);
    if (!url.isValid())
        return {};
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http"))
        return {};
    QString host = url.host(QUrl::EncodeUnicode).toLower();
    while (host.endsWith(QLatin1Char('.')))
        host.chop(1);
    return host;
}

} // namespace omaweb
