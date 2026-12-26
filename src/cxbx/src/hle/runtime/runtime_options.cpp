#include "runtime_options.h"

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
        const bool profiles = !std::getenv("CXBX_NO_TITLE_PROFILE");
        const auto* gpu = std::getenv("CXBX_NV2A_GPU");
        const char mode = !gpu ? '\0' : std::strlen(gpu) < 8 ? gpu[0]
                                                             : '0';
        return ResolveOptions(titleId, profiles, mode);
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
