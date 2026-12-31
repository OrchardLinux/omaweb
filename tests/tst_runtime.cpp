#include "core/runtime.h"

#include <QTest>

using namespace omaweb;

class RuntimeTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void physicalMemoryBoundaries()
    {
        constexpr qint64 gib = qint64(1) << 30;
        const auto ipad = runtimePolicy(972704 * 1024, 2);
        QVERIFY(ipad.constrained());
        QVERIFY(ipad.lowMemory);
        QCOMPARE(ipad.webLimitMiB(), 384u);
        QCOMPARE(ipad.networkLimitMiB(), 64u);
        QCOMPARE(ipad.pollSeconds(), 5.0);
        QVERIFY(runtimePolicy(gib, 1).constrained());
        QVERIFY(!runtimePolicy(gib, 4).constrained());
        QVERIFY(!runtimePolicy(gib, -1).constrained());
        QVERIFY(!runtimePolicy(gib + 1, 2).constrained());
        const auto larger = runtimePolicy(2 * gib, 2);
        QVERIFY(larger.lowMemory);
        QCOMPARE(larger.webLimitMiB(), 768u);
        QCOMPARE(larger.networkLimitMiB(), 96u);
        QCOMPARE(larger.pollSeconds(), 10.0);
        QVERIFY(!runtimePolicy(2 * gib + 1, 2).lowMemory);
        QVERIFY(!runtimePolicy(0, 2).lowMemory);
        QVERIFY(!runtimePolicy(-1, 2).constrained());
    }

    void environment()
    {
        // This executable has its own environment.
        const char *cpu = "WEBKIT_SKIA_CPU_PAINTING_THREADS";
        const char *gpu = "WEBKIT_SKIA_GPU_PAINTING_THREADS";
        const char *gc = "JSC_numberOfGCMarkers";
        for (auto name : {cpu, gpu, gc, "OMAWEB_SKIA_THREADS_AUTO", "WEBKIT_SKIA_ENABLE_DDL", "OMAWEB_SKIA_DDL_AUTO"})
            qunsetenv(name);
        configureEnvironment(runtimePolicy(0, -1), false);
        QVERIFY(!qEnvironmentVariableIsSet(cpu));
        QVERIFY(!qEnvironmentVariableIsSet(gpu));
        QVERIFY(!qEnvironmentVariableIsSet(gc));
        const auto small = runtimePolicy(972704 * 1024, 2);
        configureEnvironment(small, true);
        QCOMPARE(qgetenv(cpu), QByteArray("1"));
        QCOMPARE(qgetenv(gc), QByteArray("2"));
        QCOMPARE(qgetenv("WEBKIT_SKIA_ENABLE_DDL"), QByteArray("0"));
        QVERIFY(!qEnvironmentVariableIsSet(gpu));
        qunsetenv(gc);
        configureEnvironment(runtimePolicy(972704 * 1024, 1), true);
        QCOMPARE(qgetenv(gc), QByteArray("1"));
        qputenv(cpu, "3");
        qputenv(gc, "1");
        configureEnvironment(small, false);
        QCOMPARE(qgetenv(cpu), QByteArray("3"));
        QCOMPARE(qgetenv(gc), QByteArray("1"));
        QCOMPARE(qgetenv(gpu), QByteArray("1"));
    }
};

QTEST_GUILESS_MAIN(RuntimeTest)
#include "tst_runtime.moc"
