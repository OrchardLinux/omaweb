#include "storagequota.h"

#include <QFile>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <vector>

#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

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

// The bytes the files below the directory open at fd take on disk; closes
// fd. Doesn't follow symbolic links (it counts the link itself), stays on the
// directory's file system, and skips the directories named in skipped.
//
// No fts: on 32-bit ARM glibc's fts reads directories with 32-bit offsets
// even in its 64-bit build (io/fts.c, __readdir), and ext4 hands a 64-bit
// process (a 32-bit program under qemu-arm) 64-bit offsets, so readdir fails
// with EOVERFLOW and fts sees an empty directory. readdir and fstatat here
// take 64-bit offsets (_FILE_OFFSET_BITS=64, CMakeLists.txt), which also
// counts files over 2 GiB, whose 32-bit stat fails with EOVERFLOW.
quint64 allocatedBelow(int fd, const QByteArray &path, dev_t device, const std::vector<QByteArray> &skipped)
{
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return 0;
    }
    quint64 bytes = 0;
    while (const dirent *entry = readdir(dir)) {
        const char *name = entry->d_name;
        if (!std::strcmp(name, ".") || !std::strcmp(name, ".."))
            continue;
        struct stat status;
        if (fstatat(dirfd(dir), name, &status, AT_SYMLINK_NOFOLLOW) != 0)
            continue;
        if (!S_ISDIR(status.st_mode)) {
            bytes += quint64(status.st_blocks) * 512;
            continue;
        }
        const QByteArray child = path + '/' + name;
        if (status.st_dev != device || std::find(skipped.begin(), skipped.end(), child) != skipped.end())
            continue;
        const int childFd = openat(dirfd(dir), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (childFd >= 0)
            bytes += allocatedBelow(childFd, child, device, skipped);
    }
    closedir(dir);
    return bytes;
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
    const int fd = open(path.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return volume;
    struct stat status;
    if (fstat(fd, &status) != 0) {
        close(fd);
        return volume;
    }
    volume.siteData = allocatedBelow(fd, path, status.st_dev, skipped);
    return volume;
}

} // namespace omaweb
