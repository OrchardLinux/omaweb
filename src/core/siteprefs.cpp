#include "siteprefs.h"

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

} // namespace omaweb
