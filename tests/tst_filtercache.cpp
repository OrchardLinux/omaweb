// The content filter's compile-once, load-from-cache plan, against a store
// that stands in for WebKit's WebKitUserContentFilterStore.
#include "core/filtercache.h"

#include <QCryptographicHash>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <map>

using namespace omaweb;

namespace {

// Keeps "compiled" filters in memory like WebKit keeps them on disk, and
// answers asynchronously like WebKit does.
class MemoryStore : public FilterStore
{
public:
    std::map<QString, QByteArray> stored;
    QStringList calls;
    bool failCompile = false;

    void load(const QString &identifier, std::function<void(bool)> done) override
    {
        calls << "load:" + identifier;
        const bool ok = stored.count(identifier) > 0;
        QTimer::singleShot(0, [done, ok] { done(ok); });
    }
    void compile(const QString &identifier, const QString &path, std::function<void(bool, const QString &)> done) override
    {
        calls << "compile:" + identifier;
        QFile file(path);
        const bool ok = !failCompile && file.open(QIODevice::ReadOnly);
        if (ok)
            stored[identifier] = file.readAll();
        QTimer::singleShot(0, [done, ok] { done(ok, ok ? QString() : QStringLiteral("compile failed")); });
    }
    void removeAllExcept(const QString &identifier) override
    {
        calls << "prune:" + identifier;
        for (auto it = stored.begin(); it != stored.end();)
            it = it->first == identifier ? std::next(it) : stored.erase(it);
    }
};

void writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(contents);
}

FilterCache::Status run(FilterCache &cache)
{
    QSignalSpy spy(&cache, &FilterCache::finished);
    cache.start();
    if (!spy.wait(5000))
        return FilterCache::Status::Idle;
    return cache.status();
}

} // namespace

class FilterCacheTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void compilesOnceThenLoads()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.json"), "[]\n");
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;

        FilterCache first(&store, rules.path(), config.filePath("filter-allowlist"));
        QCOMPARE(run(first), FilterCache::Status::Compiled);
        QCOMPARE(store.calls, (QStringList{"load:v1", "compile:v1", "prune:v1"}));
        QVERIFY(first.ready());

        store.calls.clear();
        FilterCache second(&store, rules.path(), config.filePath("filter-allowlist"));
        QCOMPARE(run(second), FilterCache::Status::Cached);
        QCOMPARE(store.calls, (QStringList{"load:v1"}));
    }

    void newRulesReplaceOld()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.json"), "[]\n");
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;
        FilterCache first(&store, rules.path(), config.filePath("allow"));
        QCOMPARE(run(first), FilterCache::Status::Compiled);

        writeFile(rules.filePath("rules.version"), "v2\n");
        FilterCache second(&store, rules.path(), config.filePath("allow"));
        QCOMPARE(run(second), FilterCache::Status::Compiled);
        QCOMPARE(store.stored.size(), size_t(1));
        QVERIFY(store.stored.count("v2"));
    }

    void identifierFromContentsWithoutVersionFile()
    {
        QTemporaryDir rules, config;
        const QByteArray json = "[{\"trigger\":{\"url-filter\":\"x\"},\"action\":{\"type\":\"block\"}}]\n";
        writeFile(rules.filePath("rules.json"), json);
        MemoryStore store;
        FilterCache cache(&store, rules.path(), config.filePath("allow"));
        QCOMPARE(run(cache), FilterCache::Status::Compiled);
        QCOMPARE(cache.identifier(), QString::fromLatin1(QCryptographicHash::hash(json, QCryptographicHash::Sha256).toHex()));
    }

    void missingRulesFail()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;
        FilterCache cache(&store, rules.path(), config.filePath("allow"));
        QCOMPARE(run(cache), FilterCache::Status::Failed);
        QVERIFY(!cache.ready());
        QVERIFY(!cache.appliesTo("example.com"));
        QVERIFY(cache.error().contains("rules.json"));
    }

    void compileFailureIsReported()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.json"), "[]\n");
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;
        store.failCompile = true;
        FilterCache cache(&store, rules.path(), config.filePath("allow"));
        QCOMPARE(run(cache), FilterCache::Status::Failed);
        QCOMPARE(cache.error(), QString("compile failed"));
    }

    void allowlistCreatedAndHonoured()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.json"), "[]\n");
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;
        const QString allow = config.filePath("sub/filter-allowlist");

        FilterCache first(&store, rules.path(), allow);
        QCOMPARE(run(first), FilterCache::Status::Compiled);
        QFile created(allow);
        QVERIFY(created.open(QIODevice::ReadOnly));
        QVERIFY(created.readAll().startsWith("# Turn off content blocking"));
        created.close();
        QVERIFY(first.appliesTo("example.com"));

        writeFile(allow, "# mine\nexample.com\n");
        FilterCache second(&store, rules.path(), allow);
        QCOMPARE(run(second), FilterCache::Status::Cached);
        QVERIFY(!second.appliesTo("example.com"));
        QVERIFY(second.appliesTo("other.example"));
    }

    void notReadyBeforeFinish()
    {
        QTemporaryDir rules, config;
        writeFile(rules.filePath("rules.json"), "[]\n");
        writeFile(rules.filePath("rules.version"), "v1\n");
        MemoryStore store;
        FilterCache cache(&store, rules.path(), config.filePath("allow"));
        cache.start();
        QCOMPARE(cache.status(), FilterCache::Status::Loading);
        QVERIFY(!cache.appliesTo("example.com"));
        QTRY_VERIFY(cache.done());
    }
};

QTEST_GUILESS_MAIN(FilterCacheTest)
#include "tst_filtercache.moc"
