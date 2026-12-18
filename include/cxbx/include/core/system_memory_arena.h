#pragma once

#include <cstdint>

// The MmAllocateSystemMemory arena: its address range, and how to tell a
// range that is already reserved for it from one something else occupies.
//
// The kernel emulation carves a title's MmAllocateSystemMemory allocations
// out of one reserved range. It used to reserve that range lazily, at the
// title's first call. By then the loader had mapped the application-
// compatibility databases top-down below the launcher's 0xF0000000 trap
// fence -- straight into this range -- so the reservation failed for the
// life of the process and every allocation returned NULL. Arx Fatalis
// jumped wild ~30 s in on the first one it used. The launcher now reserves
// the range in the child before its first thread runs; the kernel emulation
// adopts that reservation, or makes its own when launched without the
// launcher.

namespace cxbx::core
{

// 512 MiB above every identity-mapped guest address and below the trap
// apertures the launcher fences at 0xF0000000.
constexpr std::uint32_t SystemMemoryBase = 0xD0000000u;
constexpr std::uint32_t SystemMemoryLimit = 0xF0000000u;

// MEMORY_BASIC_INFORMATION reduced to what the decision needs.
struct MemoryRegion
{
    std::uint32_t Base = 0;
    std::uint32_t Size = 0;
    std::uint32_t State = 0;
    std::uint32_t Protect = 0;
    std::uint32_t Type = 0;
};

// Win32 memory states and types, so this header needs no windows.h.
constexpr std::uint32_t MemoryCommit = 0x1000u;
constexpr std::uint32_t MemoryReserve = 0x2000u;
constexpr std::uint32_t MemoryFree = 0x10000u;
constexpr std::uint32_t MemoryPrivate = 0x20000u;
constexpr std::uint32_t MemoryMapped = 0x40000u;
constexpr std::uint32_t MemoryImage = 0x1000000u;

// Reports the region containing Address. False when it cannot be queried.
using MemoryRegionQuery = bool (*)(void* context, std::uint32_t address,
                                   MemoryRegion* region);

enum class ReservedRangeVerdict
{
    // Every page of the range is reserved, uncommitted, private memory:
    // ready to be committed page by page.
    Reserved,
    // A page of the range is not that. Region describes the first one.
    Blocking,
    // The walk could not be completed: a query failed or reported no
    // progress. Region.Base is the address it stopped at.
    Unqueryable,
};

struct ReservedRangeCheck
{
    ReservedRangeVerdict Verdict;
    MemoryRegion Region;
};

inline ReservedRangeCheck CheckReservedRange(std::uint32_t base,
                                             std::uint32_t limit,
                                             MemoryRegionQuery query,
                                             void* context)
{
    std::uint32_t cursor = base;
    while(cursor < limit)
    {
        MemoryRegion region = {};
        const std::uint32_t next = query(context, cursor, &region)
                                       ? region.Base + region.Size
                                       : cursor;
        if(next <= cursor)
        {
            return { ReservedRangeVerdict::Unqueryable, { cursor } };
        }
        if(region.State != MemoryReserve || region.Type != MemoryPrivate)
        {
            return { ReservedRangeVerdict::Blocking, region };
        }
        cursor = next;
    }
    return { ReservedRangeVerdict::Reserved, {} };
}

} // namespace cxbx::core
