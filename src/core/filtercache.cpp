#include "filtercache.h"

#include "siteprefs.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>

namespace omaweb {

FilterCache::FilterCache(FilterStore *store, const QString &rulesDir, const QString &allowlistPath, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_rulesDir(rulesDir)
    , m_allowlistPath(allowlistPath)
{
}

QString FilterCache::statusName(Status status)
{
    switch (status) {
    case Status::Idle: return QStringLiteral("idle");
    case Status::Loading: return QStringLiteral("loading");
    case Status::Cached: return QStringLiteral("cached");
    case Status::Compiled: return QStringLiteral("compiled");
    case Status::Failed: return QStringLiteral("failed");
    }
    return {};
}

void FilterCache::start()
{
    if (m_status != Status::Idle)
        return;
    m_status = Status::Loading;
    m_startedMs = QDateTime::currentMSecsSinceEpoch();

    QDir().mkpath(QFileInfo(m_allowlistPath).absolutePath());
    if (!QFileInfo::exists(m_allowlistPath)) {
        QFile allowlist(m_allowlistPath);
        if (allowlist.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            allowlist.write("# Turn off content blocking on these exact page hosts, one per line.\n");
    }
    m_allowlist = readHosts(m_allowlistPath);

    const QString rulesPath = m_rulesDir + QLatin1String("/rules.json");
    QFile version(m_rulesDir + QLatin1String("/rules.version"));
    if (version.open(QIODevice::ReadOnly))
        m_identifier = QString::fromLatin1(version.readAll()).trimmed();
    if (m_identifier.isEmpty()) {
        // No identifier shipped: name the compiled filter after the rules'
        // contents, as tools/update-web-filter.py does.
        QFile rules(rulesPath);
        if (!rules.open(QIODevice::ReadOnly)) {
            finish(Status::Failed, QStringLiteral("cannot read %1").arg(rulesPath));
            return;
        }
        m_identifier = QString::fromLatin1(QCryptographicHash::hash(rules.readAll(), QCryptographicHash::Sha256).toHex());
    }

    QPointer<FilterCache> self(this);
    m_store->load(m_identifier, [self, rulesPath](bool ok) {
        if (!self)
            return;
        if (ok) {
            self->finish(Status::Cached);
            return;
        }
        if (!QFileInfo::exists(rulesPath)) {
            self->finish(Status::Failed, QStringLiteral("missing %1").arg(rulesPath));
            return;
        }
        self->m_store->compile(self->m_identifier, rulesPath, [self](bool ok, const QString &error) {
            if (!self)
                return;
            if (!ok) {
                self->finish(Status::Failed, error);
                return;
            }
            self->m_store->removeAllExcept(self->m_identifier);
            self->finish(Status::Compiled);
        });
    });
}

void FilterCache::finish(Status status, const QString &error)
{
    m_status = status;
    m_error = error;
    m_elapsedMs = QDateTime::currentMSecsSinceEpoch() - m_startedMs;
    Q_EMIT finished(status);
}

bool FilterCache::appliesTo(const QString &host) const
{
    return ready() && !m_allowlist.contains(host);
}

} // namespace omaweb
