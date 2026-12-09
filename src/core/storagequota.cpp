#include "storagequota.h"

#include <QFile>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <vector>

#include <fts.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace omaweb {

namespace {

constexpr quint64 MiB = quint64(1) << 20;
constexpr quint64 GiB = quint64(1) << 30;

double ratioOr(const QByteArray &text, double fallback)
{
    bool ok = false;
    const double ratio = text.toDouble(&ok);
    return ok && ratio >= 0 && ratio <= 1 ? ratio : fallback;
}

} // namespace

StorageRatios storageRatios(const StorageVolume &volume, const QByteArray &originOverride, const QByteArray &totalOverride)
{
    StorageRatios ratios {0.25, 0.5};
    if (volume.capacity) {
        // WebKit's capacity: the volume's size rounded up to whole GiB.
        const double capacity = double((volume.capacity + GiB - 1) / GiB * GiB);
        const double reserve = std::max(double(volume.capacity) / 10, 1.5 * GiB);
        const double room = std::max(0.0, double(volume.free) - reserve);
        const double stored = double(volume.siteData);

        const double origin = std::min(capacity / 4, std::max(double(64 * MiB), room / 2));
        // Never below what WebKit may count as stored, so it evicts nothing.
        const double floor = stored + stored / 8 + 64 * MiB;
        const double total = std::max(floor, std::min(capacity / 2, stored + room / 2));
        ratios = {std::min(1.0, origin / capacity), std::min(1.0, total / capacity)};
    }
    return {ratioOr(originOverride, ratios.origin), ratioOr(totalOverride, ratios.total)};
}

StorageVolume storageVolume(const QString &directory, const QStringList &skip)
{
    StorageVolume volume;
    const QByteArray path = QFile::encodeName(directory);
    struct statvfs fs;
    if (statvfs(path.constData(), &fs) == 0) {
        volume.capacity = quint64(fs.f_blocks) * fs.f_frsize;
        volume.free = quint64(fs.f_bavail) * fs.f_frsize;
    }

    std::vector<QByteArray> skipped;
    for (const QString &name : skip)
        skipped.push_back(path + '/' + QFile::encodeName(name));
    char *roots[] = {const_cast<char *>(path.constData()), nullptr};
    FTS *walk = fts_open(roots, FTS_PHYSICAL | FTS_NOCHDIR | FTS_XDEV, nullptr);
    if (!walk)
        return volume;
    while (FTSENT *entry = fts_read(walk)) {
        switch (entry->fts_info) {
        case FTS_D:
            if (std::find(skipped.begin(), skipped.end(), QByteArray(entry->fts_path)) != skipped.end())
                fts_set(walk, entry, FTS_SKIP);
            break;
        case FTS_F:
        case FTS_SL:
        case FTS_DEFAULT:
            volume.siteData += quint64(entry->fts_statp->st_blocks) * 512;
            break;
        default:
            break;
        }
    }
    fts_close(walk);
    return volume;
}

} // namespace omaweb
