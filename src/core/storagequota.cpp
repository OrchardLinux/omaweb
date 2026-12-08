#include "storagequota.h"

namespace omaweb {

namespace {

double ratioOr(const QByteArray &text, double fallback)
{
    bool ok = false;
    const double ratio = text.toDouble(&ok);
    return ok && ratio >= 0 && ratio <= 1 ? ratio : fallback;
}

} // namespace

StorageRatios storageRatios(const QByteArray &originOverride, const QByteArray &totalOverride)
{
    return {ratioOr(originOverride, 0.25), ratioOr(totalOverride, 0.5)};
}

} // namespace omaweb
