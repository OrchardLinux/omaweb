#include "runtime.h"
#include "devbuild.h"

#include <QByteArray>
#include <unistd.h>

namespace omaweb {

RuntimePolicy runtimePolicy(qint64 bytes, long cores)
{
    return {bytes > 0 && bytes <= (qint64(2) << 30), bytes > 0 && bytes <= (qint64(1) << 30),
            cores > 0 && cores <= 2, cores == 1};
}

const RuntimePolicy &devicePolicy()
{
    static const auto policy = [] {
        const long pages = sysconf(_SC_PHYS_PAGES);
        const long pageSize = sysconf(_SC_PAGE_SIZE);
        return runtimePolicy(pages > 0 && pageSize > 0 ? qint64(pages) * pageSize : 0,
                             sysconf(_SC_NPROCESSORS_ONLN));
    }();
    return policy;
}

// Before Qt opens its own GL context and before a resident session can
// spawn a WebKit process. Explicit driver and WebKit settings win.
void configureEnvironment(RuntimePolicy policy, bool software)
{
    // Zink builds that know ZINK_IDLE_TRIM release idle buffer memory;
    // other drivers ignore it.
    if (!qEnvironmentVariableIsSet("ZINK_IDLE_TRIM") && OMAWEB_DEV_SWITCH("OMAWEB_ZINK_IDLE_TRIM") != "0")
        qputenv("ZINK_IDLE_TRIM", "1");
    // No multisampled Skia surfaces with at most 2 GiB.
    if (!qEnvironmentVariableIsSet("WEBKIT_SKIA_MSAA_SAMPLE_COUNT")) {
        const auto samples = OMAWEB_DEV_SWITCH("OMAWEB_SKIA_MSAA");
        if (samples == "4" || samples == "0")
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", samples);
        else if (samples.isEmpty() && policy.lowMemory)
            qputenv("WEBKIT_SKIA_MSAA_SAMPLE_COUNT", "0");
    }
    // One or two cores: no Skia display lists and one GPU painting thread.
    if (policy.fewCores && !qEnvironmentVariableIsSet("WEBKIT_SKIA_ENABLE_DDL")
        && OMAWEB_DEV_SWITCH("OMAWEB_SKIA_DDL_AUTO") != "1")
        qputenv("WEBKIT_SKIA_ENABLE_DDL", "0");
    if (!software && policy.fewCores && !qEnvironmentVariableIsSet("WEBKIT_SKIA_GPU_PAINTING_THREADS")
        && OMAWEB_DEV_SWITCH("OMAWEB_SKIA_THREADS_AUTO") != "1")
        qputenv("WEBKIT_SKIA_GPU_PAINTING_THREADS", "1");

    // CPU raster work (including fallback tiles) competes with page JS.
    // Keep parallel marking available, bounded by the two physical cores.
    if (policy.constrained()) {
        if (!qEnvironmentVariableIsSet("WEBKIT_SKIA_CPU_PAINTING_THREADS") && OMAWEB_DEV_SWITCH("OMAWEB_SKIA_THREADS_AUTO") != "1")
            qputenv("WEBKIT_SKIA_CPU_PAINTING_THREADS", "1");
        if (!qEnvironmentVariableIsSet("JSC_numberOfGCMarkers"))
            qputenv("JSC_numberOfGCMarkers", policy.singleCore ? "1" : "2");
    }
}

} // namespace omaweb
