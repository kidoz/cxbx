// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

namespace cxbx::kernel
{
enum class MemoryAccess
{
    Read,
    Write
};

// A query returns a readable region containing the requested address, or
// an empty region for inaccessible pages and failed queries.
struct MappedRegion
{
    std::uintptr_t base;
    std::size_t size;
    bool writable;
};

template <class Query>
[[nodiscard]] bool IsMappedRange(std::uintptr_t address, std::size_t size,
                                 MemoryAccess access, Query query)
{
    constexpr auto lastAddress = (std::numeric_limits<std::uintptr_t>::max)();
    if(address == 0 || size == 0 || size > lastAddress - address)
    {
        return false;
    }

    const auto end = address + size;
    while(address < end)
    {
        const MappedRegion region = query(address);
        if(region.base > address || region.size > lastAddress - region.base ||
           region.size <= address - region.base || (access == MemoryAccess::Write && !region.writable))
        {
            return false;
        }
        address = region.base + region.size;
    }
    return true;
}
} // namespace cxbx::kernel
