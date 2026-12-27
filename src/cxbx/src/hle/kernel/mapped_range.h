// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>

namespace cxbx::kernel
{
enum class MemoryAccess
{
    Read,
    Write
};

// A query returns a mapped region containing the requested address, or
// an empty region for inaccessible pages and failed queries.
struct MappedRegion
{
    std::uintptr_t base;
    std::size_t size;
    bool writable;
    bool executable{};
    bool readable{ true };
    bool imageMapping{};
    std::uintptr_t allocationBase{}; // Zero if the host reports only mapping boundaries.

    [[nodiscard]] std::size_t Remaining(std::uintptr_t address) const noexcept
    {
        if(address < base || size > UINTPTR_MAX - base || address - base >= size)
        {
            return 0;
        }
        return size - (address - base);
    }
};

// Only callers that can supply their own padding may use a partial span.
template <class Query>
[[nodiscard]] std::size_t MappedPrefix(std::uintptr_t address, std::size_t size,
                                       MemoryAccess access, Query query)
{
    if(!address || size > UINTPTR_MAX - address)
    {
        return 0;
    }
    const auto end = address + size;
    while(address < end)
    {
        const MappedRegion region = query(address);
        const auto available = region.Remaining(address);
        if(!available || !region.readable || (access == MemoryAccess::Write && !region.writable))
        {
            break;
        }
        if(available >= end - address)
        {
            return size;
        }
        address += available;
    }
    return size - (end - address);
}

template <class Query>
[[nodiscard]] bool IsMappedRange(std::uintptr_t address, std::size_t size,
                                 MemoryAccess access, Query query)
{
    return size != 0 && MappedPrefix(address, size, access, query) == size;
}
} // namespace cxbx::kernel
