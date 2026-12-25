// Site storage limits: a free-space reserve the quotas never hand out, and a
// total quota that never drops below what sites keep already.
#include "core/storagequota.h"

#include <QDir>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

using namespace omaweb;

namespace {

constexpr quint64 MiB = quint64(1) << 20;
constexpr quint64 GiB = quint64(1) << 30;

// The quotas in bytes, as WebKit computes them from the ratios (capacity
// rounded up to whole GiB).
struct Quotas {
    double origin;
    double total;
};

Quotas quotas(const StorageVolume &volume)
{
    const auto ratios = storageRatios(volume);
    const double capacity = double((volume.capacity + GiB - 1) / GiB * GiB);
    return {ratios.origin * capacity, ratios.total * capacity};
}

// A 16 GB device's volume: about 14.5 GiB, so the reserve is 1.5 GiB.
const quint64 volume16 = quint64(14.5 * GiB);

} // namespace

class StorageQuotaTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void nearlyFullDiskKeepsStoredDataAndReserve()
    {
        // The iPad case: 602 MB free, a game keeping 2.5 GB. Nothing may
        // grow, and the total stays above what is stored (no eviction).
        const StorageVolume volume {volume16, 602 * 1000 * 1000, quint64(2.5 * 1000 * 1000 * 1000)};
        const Quotas q = quotas(volume);
        QCOMPARE(q.origin, double(64 * MiB));
        QVERIFY(q.total >= double(volume.siteData) * 1.125);
        QVERIFY(q.total <= double(volume.siteData) * 1.125 + 64 * MiB + 1);
    }

    void growthStopsAtTheReserve()
    {
        // 6 GiB free, 1 GiB stored: 4.5 GiB room above the 1.5 GiB reserve.
        const StorageVolume volume {volume16, 6 * GiB, 1 * GiB};
        const Quotas q = quotas(volume);
        QCOMPARE(q.origin, 2.25 * GiB);
        QCOMPARE(q.total, 1 * GiB + 2.25 * GiB);
        // Every site at its quota, sites together at theirs: the reserve and
        // more stays free.
        const double written = q.total - double(volume.siteData);
        QVERIFY(double(volume.free) - written >= 1.5 * GiB);
    }

    void reserveIsATenthOfLargeVolumes()
    {
        // 128 GiB volume, 14 GiB free: reserve 12.8 GiB, room 1.2 GiB.
        const StorageVolume volume {128 * GiB, 14 * GiB, 0};
        const Quotas q = quotas(volume);
        QCOMPARE(q.origin, 0.6 * GiB);
        QCOMPARE(q.total, 0.6 * GiB);
    }

    void roomyDiskCapsOneSiteAtAQuarter()
    {
        // 64 GiB volume with 40 GiB free: 33.6 GiB room; one site at most a
        // quarter of the volume, sites together may add half the room.
        const auto ratios = storageRatios({64 * GiB, 40 * GiB, 0});
        QCOMPARE(ratios.origin, 0.25);
        QCOMPARE(ratios.total, 16.8 / 64);
    }

    void storedDataAboveHalfIsNeverEvicted()
    {
        // Sites keep 9 GiB of a 14.5 GiB volume: the half-volume cap must
        // not push the total below it.
        const StorageVolume volume {volume16, 2 * GiB, 9 * GiB};
        QVERIFY(quotas(volume).total >= 9 * GiB);
    }

    void unreadableVolumeGetsThePlainShares()
    {
        const auto ratios = storageRatios({});
        QCOMPARE(ratios.origin, 0.25);
        QCOMPARE(ratios.total, 0.5);
    }

    void developerOverrides()
    {
        const auto ratios = storageRatios({volume16, 600 * MiB, 0}, "0.1", "0.9");
        QCOMPARE(ratios.origin, 0.1);
        QCOMPARE(ratios.total, 0.9);
    }

    void invalidOverridesAreIgnored()
    {
        const StorageVolume volume {64 * GiB, 40 * GiB, 0};
        const auto computed = storageRatios(volume);
        for (const QByteArray &bad : {QByteArray("1.5"), QByteArray("-0.1"), QByteArray("junk")}) {
            const auto ratios = storageRatios(volume, bad, bad);
            QCOMPARE(ratios.origin, computed.origin);
            QCOMPARE(ratios.total, computed.total);
        }
    }

    void measuresTheDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("storage/site")));
        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("apps/game")));
        // Random bytes: a compressing file system (btrfs, ZFS) would store
        // a run of one byte in next to no blocks.
        auto write = [&](const QString &name, qint64 size) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QByteArray bytes(size, Qt::Uninitialized);
            QRandomGenerator::global()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), size / 4);
            QVERIFY(file.write(bytes) == size);
        };
        write(QStringLiteral("storage/site/data"), 3 * MiB);
        write(QStringLiteral("apps/game/data"), 5 * MiB);
        // A file over 2 GiB, sparse but for its last MiB: its size needs 64
        // bits on 32-bit ARM too.
        {
            QFile file(dir.filePath(QStringLiteral("storage/site/large")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(3 * GiB - MiB));
            QVERIFY(file.seek(3 * GiB - MiB));
            QByteArray bytes(MiB, Qt::Uninitialized);
            QRandomGenerator::global()->fillRange(reinterpret_cast<quint32 *>(bytes.data()), MiB / 4);
            QVERIFY(file.write(bytes) == qint64(MiB));
        }

        const StorageVolume all = storageVolume(dir.path());
        QVERIFY(all.capacity > 0);
        QVERIFY(all.free <= all.capacity);
        QVERIFY(all.siteData >= 9 * MiB);
        const StorageVolume browser = storageVolume(dir.path(), {QStringLiteral("apps")});
        QVERIFY(browser.siteData >= 4 * MiB);
        QVERIFY(browser.siteData < 5 * MiB);
        QCOMPARE(storageVolume(dir.filePath(QStringLiteral("missing"))).siteData, quint64(0));
    }
};

QTEST_GUILESS_MAIN(StorageQuotaTest)
#include "tst_storagequota.moc"
