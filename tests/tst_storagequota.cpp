// Site storage limits: fixed shares of the volume, never sized from free
// space, so a fuller disk never makes WebKit evict stored site data.
#include "core/storagequota.h"

#include <QTest>

using namespace omaweb;

class StorageQuotaTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void fixedShares()
    {
        // The shares take no free-space or usage input at all: the iPad case
        // (14 GB volume, 602 MB free, 2.5 GB stored) gets the same quarter
        // and half as an empty disk.
        const auto ratios = storageRatios();
        QCOMPARE(ratios.origin, 0.25);
        QCOMPARE(ratios.total, 0.5);
    }

    void developerOverrides()
    {
        const auto ratios = storageRatios("0.1", "0.9");
        QCOMPARE(ratios.origin, 0.1);
        QCOMPARE(ratios.total, 0.9);
    }

    void invalidOverridesAreIgnored()
    {
        for (const QByteArray &bad : {QByteArray("1.5"), QByteArray("-0.1"), QByteArray("junk")}) {
            const auto ratios = storageRatios(bad, bad);
            QCOMPARE(ratios.origin, 0.25);
            QCOMPARE(ratios.total, 0.5);
        }
    }
};

QTEST_GUILESS_MAIN(StorageQuotaTest)
#include "tst_storagequota.moc"
