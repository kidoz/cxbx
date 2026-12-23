// SPDX-License-Identifier: MIT
#pragma once

// Included after volk.h. All access is serialized by QueueMutex.
#include <chrono>
#include <vector>
#include <cstdint>
#include <cstdio>

namespace cxbx::d3d8::vulkan
{
struct FrameProfile
{
    using Clock = std::chrono::steady_clock;
    using Duration = Clock::duration;
    struct Costs
    {
        Duration draw{}, texture{}, wait{}, acquire{}, present{};
        Duration decode{}, copy{};
        unsigned hits = 0, cold = 0, changed = 0, uncached = 0;
        unsigned reuploads = 0, superseded = 0, indexed = 0, paletteChanges = 0, drains = 0;
        double gpuNs = 0;
        bool lost = false;
        unsigned draws = 0, uploads = 0, submits = 0, readbacks = 0;
        std::uint64_t bytes = 0;
    } costs;

    bool enabled = false;
    VkQueryPool queries = VK_NULL_HANDLE;
    float period = 0;
    std::uint64_t mask = 0;
    Clock::time_point previous{};
    unsigned frame = 0;

    void Initialize(VkPhysicalDevice physical, VkDevice device, unsigned family)
    {
        char value[8] = {};
        GetEnvironmentVariableA("CXBX_VK_PROFILE", value, sizeof(value));
        enabled = value[0] == '1';
        if(!enabled)
        {
            return;
        }
        unsigned count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
        if(family >= count || !families[family].timestampValidBits)
        {
            return;
        }
        mask = UINT64_MAX >> (64u - families[family].timestampValidBits);
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physical, &props);
        period = props.limits.timestampPeriod;
        VkQueryPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = 2;
        if(vkCreateQueryPool(device, &info, nullptr, &queries) != VK_SUCCESS)
        {
            queries = VK_NULL_HANDLE;
        }
    }

    void BeginSubmission(VkCommandBuffer buffer) const
    {
        if(queries)
        {
            vkCmdResetQueryPool(buffer, queries, 0, 2);
            vkCmdWriteTimestamp(buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, 0);
        }
    }

    void EndSubmission(VkCommandBuffer buffer) const
    {
        if(queries)
        {
            vkCmdWriteTimestamp(buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, 1);
        }
    }

    void Collect(VkDevice device, bool readback)
    {
        ++costs.submits;
        costs.readbacks += readback ? 1u : 0u;
        std::uint64_t ticks[2]{};
        // Only query completed submissions. Profiling never adds a GPU wait.
        if(queries && vkGetQueryPoolResults(device, queries, 0, 2, sizeof(ticks), ticks,
                                            sizeof(ticks[0]), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
        {
            costs.gpuNs += static_cast<double>((ticks[1] - ticks[0]) & mask) * period;
        }
        else
        {
            costs.lost = true;
        }
    }

    Clock::time_point Start() const
    {
        return enabled ? Clock::now() : Clock::time_point{};
    }

    void Stop(Duration& total, Clock::time_point start) const
    {
        if(enabled)
        {
            total += Clock::now() - start;
        }
    }

    void Presented()
    {
        if(!enabled)
        {
            return;
        }
        const auto now = Clock::now();
        const auto us = [](Duration d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
        printf("VKTEXCOST| v=1 frame=%u hits=%u cold=%u changed=%u uncached=%u "
               "reuploads=%u superseded=%u indexed=%u palette_changes=%u drains=%u decode=%lld copy=%lld\n",
               frame, costs.hits, costs.cold, costs.changed, costs.uncached,
               costs.reuploads, costs.superseded, costs.indexed, costs.paletteChanges, costs.drains,
               us(costs.decode), us(costs.copy));
        printf("VULKAN| profile v=1 frame=%u wall=%lld draw=%lld texture=%lld wait=%lld "
               "acquire=%lld present=%lld gpu=%lld draws=%u uploads=%u bytes=%llu submits=%u reads=%u\n",
               frame, frame ? us(now - previous) : 0LL, us(costs.draw), us(costs.texture),
               us(costs.wait), us(costs.acquire), us(costs.present),
               !queries || costs.lost ? -1LL : static_cast<long long>(costs.gpuNs / 1000.0),
               costs.draws, costs.uploads, costs.bytes, costs.submits, costs.readbacks);
        ++frame;
        previous = now;
        costs = {};
    }
};

inline FrameProfile profile{};

struct ProfileScope
{
    FrameProfile::Duration& total;
    FrameProfile::Clock::time_point start = profile.Start();
    ~ProfileScope() { profile.Stop(total, start); }
};
}
