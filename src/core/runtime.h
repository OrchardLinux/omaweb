// Small-device defaults. Unknown hardware keeps WebKit's defaults.
#pragma once

#include <QtGlobal>

namespace omaweb {

struct RuntimePolicy {
    bool lowMemory;
    bool small;
    bool fewCores;
    bool singleCore;
    bool constrained() const { return small && fewCores; }
    unsigned webLimitMiB() const { return small ? 384 : 768; }
    unsigned networkLimitMiB() const { return small ? 64 : 96; }
    double pollSeconds() const { return small ? 5.0 : 10.0; }
};

RuntimePolicy runtimePolicy(qint64 bytes, long cores);
const RuntimePolicy &devicePolicy();
void configureEnvironment(RuntimePolicy policy, bool software);

} // namespace omaweb
