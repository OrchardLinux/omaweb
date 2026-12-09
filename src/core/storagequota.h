// How much of its volume the browser lets sites store: WebKit's origin and
// total storage ratios, chosen so site data never fills the disk.
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace omaweb {

struct StorageRatios {
    double origin; // one site may keep this share of the volume
    double total;  // above this share, all sites together, WebKit evicts
};

// The data directory's volume when the browser starts, in bytes.
struct StorageVolume {
    quint64 capacity = 0; // the volume's size
    quint64 free = 0;     // what an unprivileged program may still write
    quint64 siteData = 0; // what the site data directory holds already
};

// Sizes the two quotas at startup, the only time WebKit takes them.
//
// WebKit treats them differently, and that shapes the rule:
// - Above its own quota, one site's writes are refused. Its data is kept.
// - Above the total quota, WebKit deletes whole sites' data, the least
//   recently used first (never a site in use or one that asked to persist).
//
// Free space is shared with the system: a pacman upgrade (the archives plus
// the unpacked files of a WebKit, Mesa or kernel update), the journal and
// logins need room, and a full disk breaks them. So the quotas only hand
// out free space above a reserve, and only part of it:
// - The reserve is a tenth of the volume, at least 1.5 GiB. On a 16 GB
//   device (about 14.5 GiB usable) that is 1.5 GiB, enough for a large
//   system upgrade and its package cache.
// - One site may keep up to half of the free space above the reserve, and
//   all sites together may add half of it to what they keep. Several sites
//   filling up at once therefore stop with the reserve and a quarter of the
//   rest still free. (WebKit takes one quota for every site, so a site that
//   already keeps more than its share keeps it but does not grow.)
// - One site never gets more than a quarter of the volume, all sites never
//   more than half of it, as before.
// - Each site keeps a floor of 64 MiB, so sites that store a little still
//   work on a nearly full disk; that is all a new site can take from the
//   reserve.
// - The total quota never drops below what is stored already (plus an
//   eighth and 64 MiB for what WebKit charges above the bytes on disk, such
//   as the padding of cached cross-origin responses): a quota below it
//   would make WebKit delete stored data at startup, which once cost a
//   2.5 GB game download on an iPad whose disk was nearly full. Only when
//   sites grow past the total does WebKit make room, by deleting the least
//   recently used site's data, never that of a site in use.
//
// Examples, on a 16 GB device (14.5 GiB volume, so a 1.5 GiB reserve):
// - 600 MB free: no room above the reserve. Every site keeps what it has,
//   one that has less than 64 MiB may write up to that, nothing else grows.
// - 6 GiB free: 4.5 GiB room. One site may keep up to 2.25 GiB, and all
//   sites together may add 2.25 GiB.
// A 64 GB device (64 GiB volume, 6.4 GiB reserve) with 40 GiB free: 33.6
// GiB room, so one site may keep a quarter of the volume (16 GiB) and all
// sites together may add 16.8 GiB.
//
// The ratios are of the capacity WebKit uses, the volume's size rounded up
// to whole GiB (NetworkStorageManager.cpp).
//
// originOverride/totalOverride: a developer build's switches; a ratio from 0
// to 1 replaces the computed one, anything else is ignored. A volume of size
// 0 (unreadable) gives the plain shares: a quarter and a half.
StorageRatios storageRatios(const StorageVolume &volume, const QByteArray &originOverride = {}, const QByteArray &totalOverride = {});

// The data directory's volume, and the bytes the files under it take on disk
// (allocated blocks, so never less than what WebKit counts). A directory
// that cannot be read counts as empty, a volume that cannot be read as size
// 0. Skips subdirectories named in skip (relative to directory).
StorageVolume storageVolume(const QString &directory, const QStringList &skip = {});

} // namespace omaweb
