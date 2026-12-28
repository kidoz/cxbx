// SPDX-License-Identifier: MIT
#include "vulkan_diagnostics.h"

#include <charconv>
#include <cstdio>

namespace cxbx::d3d8::vulkan
{
DrawSelection DrawSelection::Parse(std::string_view value)
{
    DrawSelection selection;
    const auto separator = value.find(':');
    if(separator == std::string_view::npos)
    {
        return {};
    }
    const auto* first = value.data();
    const auto* middle = first + separator;
    const auto* end = first + value.size();
    const auto batch = std::from_chars(first, middle, selection.batch);
    const auto draw = std::from_chars(middle + 1, end, selection.draw);
    if(batch.ec != std::errc{} || batch.ptr != middle || !selection.batch ||
       draw.ec != std::errc{} || draw.ptr != end || !selection.draw)
    {
        return {};
    }
    return selection;
}

void QueueDiagnostics::Report(VkResult result, const char* operation)
{
    if(lost)
    {
        return;
    }
    lost = result == VK_ERROR_DEVICE_LOST;
    printf("VULKAN| failure op=%s result=%d%s\n", operation, static_cast<int>(result),
           lost ? " VK_ERROR_DEVICE_LOST" : "");
    if(enabled)
    {
        const auto print = [this](const char* source, unsigned stage, std::uintptr_t id)
        {
            const auto* marker = Find(id);
            printf("VULKAN| checkpoint source=%s stage=0x%X id=%llu op=%s batch=%u draw=%u rt=%d\n",
                   source, stage, static_cast<unsigned long long>(id), marker ? marker->operation : "unknown",
                   marker ? marker->batch : 0, marker ? marker->draw : 0, marker ? marker->target : -1);
        };
        for(auto id = last; id != 0 && last - id < 8; --id)
        {
            print("cpu", 0, id);
        }
        fflush(stdout);
        // Vulkan permits this query only after device loss. Keep the error
        // path allocation-free and report if the bounded array was too small.
        if(lost && query)
        {
            std::array<VkCheckpointDataNV, 32> data{};
            for(auto& item : data)
            {
                item.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
            }
            unsigned available = 0;
            query(queue, &available, nullptr);
            unsigned count = static_cast<unsigned>(data.size());
            query(queue, &count, data.data());
            printf("VULKAN| gpu checkpoints returned=%u available=%u\n", count, available);
            for(unsigned i = 0; i < count; ++i)
            {
                print("gpu", data[i].stage, reinterpret_cast<std::uintptr_t>(data[i].pCheckpointMarker));
            }
        }
    }
    fflush(stdout);
}
} // namespace cxbx::d3d8::vulkan
