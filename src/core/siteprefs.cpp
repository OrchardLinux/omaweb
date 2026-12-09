#include "siteprefs.h"
#include "devbuild.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

namespace omaweb {

namespace {

QString normalizeHost(QString host)
{
    host = host.trimmed().toLower();
    while (host.endsWith(QLatin1Char('.')))
        host.chop(1);
    return host;
}

// flock() on a lock file next to the list, held for the object's lifetime.
class FileLock
{
public:
    explicit FileLock(const QString &path)
    {
        m_fd = ::open(QFile::encodeName(path).constData(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (m_fd >= 0 && ::flock(m_fd, LOCK_EX) != 0) {
            ::close(m_fd);
            m_fd = -1;
        }
    }
    ~FileLock()
    {
        if (m_fd >= 0)
            ::close(m_fd); // Closing releases the lock.
    }
    bool locked() const { return m_fd >= 0; }

private:
    int m_fd = -1;
};

} // namespace

QSet<QString> readHosts(const QString &path)
{
    QSet<QString> hosts;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return hosts;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString host = normalizeHost(line.section(QLatin1Char('#'), 0, 0));
        if (!host.isEmpty())
            hosts.insert(host);
    }
    return hosts;
}

QString configDir()
{
    const QByteArray override = qgetenv("OMAWEB_CONFIG_DIR");
    if (!override.isEmpty())
        return QString::fromLocal8Bit(override);
    if (const QString profile = QString::fromLocal8Bit(OMAWEB_DEV_SWITCH("OMAWEB_PROFILE")); !profile.isEmpty())
        return profile + QLatin1String("/config");
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QLatin1String("/omaweb");
}

JavaScriptPrefs::JavaScriptPrefs(const QString &directory)
    : m_directory(directory)
{
    reload();
}

QString JavaScriptPrefs::filePath() const
{
    return m_directory + QLatin1String("/javascript-off");
}

void JavaScriptPrefs::reload()
{
    m_off = readHosts(filePath());
}

bool JavaScriptPrefs::isEnabled(const QString &host) const
{
    return !m_off.contains(normalizeHost(host));
}

bool JavaScriptPrefs::setEnabled(const QString &rawHost, bool enabled, QString *error)
{
    const QString host = normalizeHost(rawHost);
    if (host.isEmpty()) {
        if (error)
            *error = QStringLiteral("no host");
        return false;
    }
    if (!QDir().mkpath(m_directory)) {
        if (error)
            *error = QStringLiteral("cannot create %1").arg(m_directory);
        return false;
    }
    FileLock lock(m_directory + QLatin1String("/.javascript-lock"));
    if (!lock.locked()) {
        if (error)
            *error = QStringLiteral("cannot lock %1").arg(filePath());
        return false;
    }

    QSet<QString> hosts = readHosts(filePath());
    if (enabled)
        hosts.remove(host);
    else
        hosts.insert(host);

    QStringList sorted(hosts.begin(), hosts.end());
    std::sort(sorted.begin(), sorted.end());
    QByteArray contents;
    for (const QString &h : std::as_const(sorted))
        contents += h.toUtf8() + '\n';

    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    m_off = hosts;
    return true;
}

SitePermissions::SitePermissions(const QString &directory)
    : m_directory(directory)
{
    reload();
}

QString SitePermissions::filePath() const
{
    return m_directory + QLatin1String("/permissions");
}

void SitePermissions::reload()
{
    m_answers = read(filePath());
}

QHash<QString, QHash<QString, bool>> SitePermissions::read(const QString &path)
{
    QHash<QString, QHash<QString, bool>> answers;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return answers;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList fields = line.section(QLatin1Char('#'), 0, 0).simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.size() != 3)
            continue;
        const QString host = normalizeHost(fields[0]);
        const QString kind = fields[1].toLower();
        const QString value = fields[2].toLower();
        if (host.isEmpty() || (value != QLatin1String("allow") && value != QLatin1String("deny")))
            continue;
        answers[host].insert(kind, value == QLatin1String("allow"));
    }
    return answers;
}

SitePermissions::Answer SitePermissions::answer(const QString &host, const QString &kind) const
{
    const auto site = m_answers.constFind(normalizeHost(host));
    if (site == m_answers.constEnd())
        return Answer::Ask;
    const auto it = site->constFind(kind.toLower());
    if (it == site->constEnd())
        return Answer::Ask;
    return *it ? Answer::Allow : Answer::Deny;
}

bool SitePermissions::remember(const QString &rawHost, const QString &rawKind, bool allowed, QString *error)
{
    const QString host = normalizeHost(rawHost);
    const QString kind = rawKind.trimmed().toLower();
    if (host.isEmpty() || kind.isEmpty() || kind.contains(QLatin1Char(' '))) {
        if (error)
            *error = QStringLiteral("no host or kind");
        return false;
    }
    if (!QDir().mkpath(m_directory)) {
        if (error)
            *error = QStringLiteral("cannot create %1").arg(m_directory);
        return false;
    }
    FileLock lock(m_directory + QLatin1String("/.permissions-lock"));
    if (!lock.locked()) {
        if (error)
            *error = QStringLiteral("cannot lock %1").arg(filePath());
        return false;
    }
    QHash<QString, QHash<QString, bool>> answers = read(filePath());
    answers[host].insert(kind, allowed);

    QStringList lines;
    for (auto site = answers.constBegin(); site != answers.constEnd(); ++site) {
        for (auto it = site->constBegin(); it != site->constEnd(); ++it)
            lines.append(site.key() + QLatin1Char(' ') + it.key() + QLatin1Char(' ') + (it.value() ? QLatin1String("allow") : QLatin1String("deny")));
    }
    std::sort(lines.begin(), lines.end());
    const QByteArray contents = lines.join(QLatin1Char('\n')).toUtf8() + '\n';
    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    m_answers = answers;
    return true;
}

DesktopPagesPrefs::DesktopPagesPrefs(const QString &directory)
    : m_directory(directory)
{
    reload();
}

QString DesktopPagesPrefs::filePath() const
{
    return m_directory + QLatin1String("/desktop-pages-sites");
}

void DesktopPagesPrefs::reload()
{
    m_choices = read(filePath());
}

QHash<QString, bool> DesktopPagesPrefs::read(const QString &path)
{
    QHash<QString, bool> choices;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return choices;
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList fields = line.section(QLatin1Char('#'), 0, 0).simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.size() != 2)
            continue;
        const QString host = normalizeHost(fields[0]);
        const QString value = fields[1].toLower();
        if (host.isEmpty() || (value != QLatin1String("on") && value != QLatin1String("off")))
            continue;
        choices.insert(host, value == QLatin1String("on"));
    }
    return choices;
}

std::optional<bool> DesktopPagesPrefs::choice(const QString &host) const
{
    const auto it = m_choices.constFind(normalizeHost(host));
    if (it == m_choices.constEnd())
        return std::nullopt;
    return *it;
}

bool DesktopPagesPrefs::setChoice(const QString &rawHost, std::optional<bool> desktop, QString *error)
{
    const QString host = normalizeHost(rawHost);
    if (host.isEmpty() || host.contains(QLatin1Char(' '))) {
        if (error)
            *error = QStringLiteral("no host");
        return false;
    }
    if (!QDir().mkpath(m_directory)) {
        if (error)
            *error = QStringLiteral("cannot create %1").arg(m_directory);
        return false;
    }
    FileLock lock(m_directory + QLatin1String("/.desktop-pages-lock"));
    if (!lock.locked()) {
        if (error)
            *error = QStringLiteral("cannot lock %1").arg(filePath());
        return false;
    }
    QHash<QString, bool> choices = read(filePath());
    if (desktop)
        choices.insert(host, *desktop);
    else
        choices.remove(host);

    QStringList lines;
    for (auto it = choices.constBegin(); it != choices.constEnd(); ++it)
        lines.append(it.key() + (it.value() ? QLatin1String(" on") : QLatin1String(" off")));
    std::sort(lines.begin(), lines.end());
    QByteArray contents;
    for (const QString &line : std::as_const(lines))
        contents += line.toUtf8() + '\n';
    QSaveFile file(filePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    m_choices = choices;
    return true;
}

} // namespace omaweb
