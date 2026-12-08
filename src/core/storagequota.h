// How much of its volume the browser lets sites store: WebKit's origin and
// total storage ratios.
#pragma once

#include <QByteArray>

namespace omaweb {

struct StorageRatios {
    double origin; // one site may keep this share of the volume
    double total;  // above this share, all sites together, WebKit evicts
};

// Fixed shares of the volume: a quarter per site, half in all. They never
// depend on free space. A share sized from free space shrinks when the disk
// fills, and a share below what a site already keeps makes WebKit evict it:
// that cost a 2.5 GB game download. With fixed shares, lower free space at
// startup no longer reduces either quota (WebKit can still evict when sites
// together pass the total share). The browser cannot know WebKit's
// charged usage before its session exists, so there is no safe way to fold a
// free-space reserve into the shares.
//
// originOverride/totalOverride: a developer build's switches; a ratio from 0
// to 1 replaces the default, anything else is ignored.
StorageRatios storageRatios(const QByteArray &originOverride = {}, const QByteArray &totalOverride = {});

} // namespace omaweb
