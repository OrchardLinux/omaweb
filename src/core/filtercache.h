// When the content filter is ready and on which pages it applies.
//
// The rules ship as JSON (data/rules.json). WebKit compiles them into its
// own format; compiling takes a moment on a phone, so the compiled filter is
// kept in WebKit's filter store under the rules' identifier
// (data/rules.version, the SHA-256 of the JSON) and loaded from there on
// every later start. A new rules file has a new identifier and is compiled
// once; compiled filters of older identifiers are removed.
//
// This is the plan of Berkay Kösebay's ContentFilter (omarchy-a#193),
// without the WebKit calls: those live behind FilterStore, so the plan can be
// tested without WebKit (engine/webkitfilterstore.* is the real store).
#pragma once

#include <QObject>
#include <QSet>
#include <QString>

#include <functional>

namespace omaweb {

class FilterStore
{
public:
    virtual ~FilterStore() = default;
    // Loads the compiled filter stored under identifier; done(true) when it
    // was there. Calls done exactly once, possibly later.
    virtual void load(const QString &identifier, std::function<void(bool ok)> done) = 0;
    // Compiles the JSON rules at path and stores them under identifier.
    virtual void compile(const QString &identifier, const QString &path,
                         std::function<void(bool ok, const QString &error)> done) = 0;
    // Removes every stored filter except identifier's (best effort).
    virtual void removeAllExcept(const QString &identifier) = 0;
};

class FilterCache : public QObject
{
    Q_OBJECT
public:
    enum class Status { Idle, Loading, Cached, Compiled, Failed };
    Q_ENUM(Status)

    // rulesDir holds rules.json and rules.version; the allowlist file
    // (exact page hosts the filter does not apply to) is created with a
    // comment when missing.
    FilterCache(FilterStore *store, const QString &rulesDir, const QString &allowlistPath,
                QObject *parent = nullptr);

    void start();

    Status status() const { return m_status; }
    bool ready() const { return m_status == Status::Cached || m_status == Status::Compiled; }
    bool done() const { return m_status != Status::Idle && m_status != Status::Loading; }
    QString error() const { return m_error; }
    QString identifier() const { return m_identifier; }
    qint64 elapsedMs() const { return m_elapsedMs; }

    // Whether the filter should be attached to a page on host.
    bool appliesTo(const QString &host) const;
    const QSet<QString> &allowlist() const { return m_allowlist; }

    static QString statusName(Status status);

Q_SIGNALS:
    void finished(omaweb::FilterCache::Status status);

private:
    void finish(Status status, const QString &error = {});

    FilterStore *m_store;
    QString m_rulesDir;
    QString m_allowlistPath;
    QString m_identifier;
    QSet<QString> m_allowlist;
    Status m_status = Status::Idle;
    QString m_error;
    qint64 m_startedMs = 0;
    qint64 m_elapsedMs = 0;
};

} // namespace omaweb
