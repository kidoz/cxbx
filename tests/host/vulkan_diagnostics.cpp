// SPDX-License-Identifier: MIT
#include "vulkan/vulkan_diagnostics.h"

#include <limits>

namespace
{
const void* recorded = nullptr;
unsigned queries = 0;
bool initialized = false;

VKAPI_ATTR void VKAPI_CALL Insert(VkCommandBuffer, const void* marker)
{
    recorded = marker;
}

VKAPI_ATTR void VKAPI_CALL Query(VkQueue, std::uint32_t* count, VkCheckpointDataNV* data)
{
    ++queries;
    if(!data)
    {
        *count = 1;
        return;
    }
    initialized = *count >= 1 && data[0].sType == VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV && !data[0].pNext;
    *count = 1;
    data[0].stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    data[0].pCheckpointMarker = const_cast<void*>(recorded);
}
} // namespace

int main()
{
    using cxbx::d3d8::vulkan::DrawSelection;
    const auto selection = DrawSelection::Parse("19:3");
    if(!selection.Matches(19, 3) || selection.Matches(19, 2) || selection.Matches(18, 3))
    {
        return 8;
    }
    for(const auto* value : { "", "0:1", "1:0", "-1:4", "1", "1:2:3", "1:3x", "4294967296:1" })
    {
        if(DrawSelection::Parse(value).batch)
        {
            return 9;
        }
    }
    auto& trace = cxbx::d3d8::vulkan::diagnostics;
    trace.Mark(nullptr, "disabled");
    if(trace.last != 0 || trace.Find(0))
    {
        return 1;
    }

    // The CPU history works without an extension. Reused slots must never
    // turn a stale GPU marker into a plausible but unrelated draw.
    trace.Reset(true);
    for(unsigned i = 0; i <= trace.history.size(); ++i)
    {
        trace.Mark(nullptr, "draw", 1, i);
    }
    if(trace.Find(1) || !trace.Find(trace.last))
    {
        return 2;
    }
    trace.Reset(true);
    trace.insert = Insert;
    trace.query = Query;
    trace.last = (std::numeric_limits<std::uintptr_t>::max)();
    trace.Mark(nullptr, "draw-indexed", 19, 3, 5);
    const auto* marker = trace.Find(reinterpret_cast<std::uintptr_t>(recorded));
    if(!marker || marker->id != 1 || marker->batch != 19 || marker->draw != 3 || marker->target != 5)
    {
        return 3;
    }
    if(!trace.Check(VK_SUCCESS, "submit") || trace.Check(VK_ERROR_OUT_OF_DEVICE_MEMORY, "allocate") || queries)
    {
        return 4;
    }
    trace.Report(VK_ERROR_DEVICE_LOST, "wait");
    trace.Report(VK_ERROR_DEVICE_LOST, "shutdown");
    if(!initialized || queries != 2 || !trace.lost)
    {
        return 5;
    }
    trace.Reset(true);
    if(trace.lost || trace.insert || trace.query || trace.Find(1))
    {
        return 6;
    }
    trace.Report(VK_ERROR_DEVICE_LOST, "no-extension");
    return queries == 2 ? 0 : 7;
}
