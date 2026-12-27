#include "runtime_options.h"
#include "core/environment.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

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
        const bool profiles = !platform::HasEnvironment("CXBX_NO_TITLE_PROFILE");
        char gpu[8]{};
        const auto length = platform::ReadEnvironment("CXBX_NV2A_GPU", gpu);
        const char mode = length < sizeof(gpu) ? gpu[0] : '0';
        char suspend[32]{};
        platform::ReadEnvironment("CXBX_SUSPEND_LOGICAL", suspend);
        return ResolveOptions(titleId, profiles, mode, suspend[0]);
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
        const auto* value = std::getenv("CXBX_NV2A_SCANOUT_LOG");
        if(value && std::strlen(value) < 16 && !std::strchr(value, '-'))
        {
            const auto count = std::strtoul(value, nullptr, 0);
            if(count > 0 && count <= INT32_MAX)
            {
                return static_cast<unsigned>(count);
            }
        }
        return 16u;
    }();
    return budget;
}
} // namespace cxbx::runtime
