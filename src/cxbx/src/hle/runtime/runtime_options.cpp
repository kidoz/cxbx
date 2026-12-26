#include "runtime_options.h"

#include <atomic>
#include <cstdlib>
#define POINTER_64 __ptr64
#include <windows.h>

namespace cxbx::runtime
{
namespace
{
constexpr Options defaults{};
constinit std::atomic<const Options*> active{ &defaults };
} // namespace

const Options& Configure(std::uint32_t titleId)
{
    static const Options selected = [titleId]
    {
        const bool profiles = !GetEnvironmentVariableA("CXBX_NO_TITLE_PROFILE", nullptr, 0);
        char gpu[8]{};
        const auto size = GetEnvironmentVariableA("CXBX_NV2A_GPU", gpu, sizeof(gpu));
        if(size >= sizeof(gpu))
            gpu[0] = '0';
        return ResolveOptions(titleId, profiles, gpu[0]);
    }();
    active.store(&selected, std::memory_order_release);
    return selected;
}

const Options& Current()
{
    return *active.load(std::memory_order_acquire);
}

unsigned ScanoutDumpBudget()
{
    static const unsigned budget = []
    {
        char value[16]{};
        const auto size = GetEnvironmentVariableA("CXBX_NV2A_SCANOUT_LOG", value, sizeof(value));
        if(size && size < sizeof(value))
        {
            const auto count = std::strtoul(value, nullptr, 0);
            if(count > 0 && count <= LONG_MAX)
                return static_cast<unsigned>(count);
        }
        return 16u;
    }();
    return budget;
}
} // namespace cxbx::runtime
