// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <cstdint>
#include <string_view>
#include <volk.h>

namespace cxbx::d3d8::vulkan
{
struct DrawSelection
{
    unsigned batch = 0;
    unsigned draw = 0;

    static DrawSelection Parse(std::string_view value);
    bool Matches(unsigned currentBatch, unsigned ordinal) const
    {
        return batch != 0 && batch == currentBatch && draw == ordinal;
    }
};

// One graphics/present queue, serialized by QueueMutex. Markers are opaque
// integers even on i686. Never follow a pointer returned by the driver.
struct QueueDiagnostics
{
    struct Marker
    {
        std::uintptr_t id;
        const char* operation;
        unsigned batch;
        unsigned draw;
        int target;
    };

    bool enabled = false;
    DrawSelection selection{};
    VkQueue queue = VK_NULL_HANDLE;
    PFN_vkCmdSetCheckpointNV insert = nullptr;
    PFN_vkGetQueueCheckpointDataNV query = nullptr;
    bool lost = false;
    std::uintptr_t last = 0;
    std::array<Marker, 4096> history{};

    void Reset(bool enable)
    {
        enabled = enable;
        selection = {};
        queue = VK_NULL_HANDLE;
        insert = nullptr;
        query = nullptr;
        lost = false;
        last = 0;
        if(enabled)
        {
            history.fill({});
        }
    }

    void Mark(VkCommandBuffer commands, const char* operation, unsigned batch = 0, unsigned draw = 0, int target = -1)
    {
        if(!enabled || lost)
        {
            return;
        }
        if(++last == 0)
        {
            ++last;
        }
        history[last % history.size()] = { last, operation, batch, draw, target };
        if(insert)
        {
            insert(commands, reinterpret_cast<const void*>(last));
        }
    }

    const Marker* Find(std::uintptr_t id) const
    {
        const auto& marker = history[id % history.size()];
        return id && marker.id == id ? &marker : nullptr;
    }

    bool Check(VkResult result, const char* operation)
    {
        if(result == VK_SUCCESS)
        {
            return true;
        }
        Report(result, operation);
        return false;
    }

    void Report(VkResult result, const char* operation);
};

inline QueueDiagnostics diagnostics;
} // namespace cxbx::d3d8::vulkan
