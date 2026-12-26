#ifndef CXBX_CORE_SYSTEM_MEMORY_ARENA_H
#define CXBX_CORE_SYSTEM_MEMORY_ARENA_H

#include <cstdint>

// The MmAllocateSystemMemory address range and startup diagnostics.
// Only the launch snapshot and the host backend can establish ownership.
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
    // All pages are private and reserved. This does not imply common ownership.
    Reserved,
    // A page of the range is not that. Region describes the first one.
    Blocking,
    // The walk could not be completed: a query failed or reported no
    // progress. Region.Base is the address it stopped at.
    Unqueryable,
};

struct ReservedRangeCheck
{
    ReservedRangeVerdict Verdict = ReservedRangeVerdict::Unqueryable;
    MemoryRegion Region;
};

inline ReservedRangeCheck CheckReservedRange(std::uint32_t base,
                                             std::uint32_t limit,
                                             MemoryRegionQuery query,
                                             void* context)
{
    if(base >= limit || !query)
        return { ReservedRangeVerdict::Unqueryable, { base } };
    std::uint32_t cursor = base;
    while(cursor < limit)
    {
        MemoryRegion region = {};
        if(!query(context, cursor, &region) || region.Base > cursor || region.Size <= cursor - region.Base ||
           region.Size > UINT32_MAX - region.Base)
        {
            return { ReservedRangeVerdict::Unqueryable, { cursor } };
        }
        if(region.State != MemoryReserve || region.Type != MemoryPrivate)
        {
            return { ReservedRangeVerdict::Blocking, region };
        }
        cursor = region.Base + region.Size;
    }
    return { ReservedRangeVerdict::Reserved, {} };
}

} // namespace cxbx::core

#endif // CXBX_CORE_SYSTEM_MEMORY_ARENA_H
