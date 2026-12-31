// Stay-warm mode: when hidden pages are trimmed.
#include "core/residentpolicy.h"

#include <QSignalSpy>
#include <QTest>

using namespace omaweb;

class ResidentPolicyTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void trimsAfterIdleWhenAllHidden()
    {
        ResidentPolicy policy;
        policy.setResident(true);
        policy.setIdleTrimMs(50);
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setVisibleWindows(0);
        policy.setHasHiddenPage(true);
        QVERIFY(policy.trimPending());
        QVERIFY(trims.wait(2000));
        QCOMPARE(trims.count(), 1);
    }

    void showingCancels()
    {
        ResidentPolicy policy;
        policy.setIdleTrimMs(100);
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setHasHiddenPage(true);
        policy.setVisibleWindows(0);
        QVERIFY(policy.trimPending());
        policy.setVisibleWindows(1);
        QVERIFY(!policy.trimPending());
        QTest::qWait(250);
        QCOMPARE(trims.count(), 0);
    }

    void zeroTurnsIdleTrimOff()
    {
        ResidentPolicy policy;
        policy.setIdleTrimMs(0);
        policy.setHasHiddenPage(true);
        policy.setVisibleWindows(0);
        QVERIFY(!policy.trimPending());
    }

    void memoryPressureTrimsHiddenAtOnce()
    {
        ResidentPolicy policy;
        policy.setIdleTrimMs(60 * 60 * 1000);
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setHasHiddenPage(true);
        policy.setVisibleWindows(0);
        policy.memoryPressure();
        QCOMPARE(trims.count(), 1);
        QVERIFY(!policy.trimPending());
    }

    void memoryPressureLeavesVisiblePages()
    {
        ResidentPolicy policy;
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setHasHiddenPage(true);
        policy.setVisibleWindows(1);
        policy.memoryPressure();
        QCOMPARE(trims.count(), 0);
    }

    void nothingToTrimWithoutHiddenPage()
    {
        ResidentPolicy policy;
        policy.setIdleTrimMs(10);
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setVisibleWindows(0);
        policy.setHasHiddenPage(false);
        QVERIFY(!policy.trimPending());
        policy.memoryPressure();
        QCOMPARE(trims.count(), 0);
    }

    void busyDefersUntilFinished()
    {
        ResidentPolicy policy;
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setIdleTrimMs(0);
        policy.setHasHiddenPage(true);
        policy.setBusy(true);
        policy.memoryPressure();
        QVERIFY(!policy.canTrim());
        QCOMPARE(trims.count(), 0);
        policy.setBusy(false);
        QVERIFY(policy.canTrim());
        QCOMPARE(trims.count(), 1);
        policy.memoryPressure();
        QCOMPARE(trims.count(), 1);
        policy.setHasHiddenPage(false);
        QVERIFY(!policy.canTrim());
    }

    void reopenCancelsDeferredTrim()
    {
        ResidentPolicy policy;
        QSignalSpy trims(&policy, &ResidentPolicy::trimRequested);
        policy.setHasHiddenPage(true);
        policy.setBusy(true);
        policy.memoryPressure();
        policy.setVisibleWindows(1);
        policy.setBusy(false);
        QCOMPARE(trims.count(), 0);
        policy.setVisibleWindows(0);
        QVERIFY(policy.trimPending());
        policy.memoryPressure();
        QVERIFY(policy.canTrim());
        // An open can race the queued teardown, even after notification.
        policy.setVisibleWindows(1);
        QVERIFY(!policy.canTrim());
        QCOMPARE(trims.count(), 1);
    }

    void timerChangeWhileHidden()
    {
        ResidentPolicy policy;
        policy.setHasHiddenPage(true);
        policy.setIdleTrimMs(0);
        QVERIFY(!policy.trimPending());
        policy.setIdleTrimMs(60000);
        QVERIFY(policy.trimPending());
        policy.memoryPressure();
        policy.setBusy(true);
        QVERIFY(!policy.canTrim());
        policy.setIdleTrimMs(0);
        policy.setBusy(false);
        QVERIFY(!policy.canTrim());
    }

    void hugeTimeoutsClamp()
    {
        ResidentPolicy policy;
        policy.setIdleTrimMs(qint64(4294967295) * 1000 / 60);
        policy.setHasHiddenPage(true);
        policy.setVisibleWindows(0);
        QVERIFY(policy.trimPending());
    }
};

QTEST_GUILESS_MAIN(ResidentPolicyTest)
#include "tst_residentpolicy.moc"
