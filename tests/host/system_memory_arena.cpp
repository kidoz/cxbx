// Check the diagnostic walk used when the system arena cannot be reserved.
// The live host-virtual-memory tests cover ownership and launcher handoff.
#include "core/system_memory_arena.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <cstdint>
#include <cstdio>
#include <vector>

namespace
{

using cxbx::core::MemoryCommit;
using cxbx::core::MemoryFree;
using cxbx::core::MemoryMapped;
using cxbx::core::MemoryPrivate;
using cxbx::core::MemoryRegion;
using cxbx::core::MemoryReserve;
using cxbx::core::ReservedRangeVerdict;

constexpr std::uint32_t Base = cxbx::core::SystemMemoryBase;
constexpr std::uint32_t Limit = cxbx::core::SystemMemoryLimit;
constexpr std::uint32_t Chunk = 16u * 1024u * 1024u;

// A scripted address space: the region containing the queried address, or
// failure past the last entry.
struct Script
{
    std::vector<MemoryRegion> Regions;
};

bool QueryScript(void* context, std::uint32_t address, MemoryRegion* region)
{
    const auto& regions = static_cast<Script*>(context)->Regions;
    for(const MemoryRegion& candidate : regions)
    {
        if(address >= candidate.Base && address < candidate.Base + candidate.Size)
        {
            *region = candidate;
            return true;
        }
    }
    return false;
}

MemoryRegion Reserved(std::uint32_t base, std::uint32_t size)
{
    return { base, size, MemoryReserve, 0, MemoryPrivate };
}

constexpr std::uint32_t AnyBase = 0xFFFFFFFFu;

// Verdict, plus the region the check stopped at when stopAt is not AnyBase.
bool Expect(const char* name, ReservedRangeVerdict expected,
            const cxbx::core::ReservedRangeCheck& actual,
            std::uint32_t stopAt = AnyBase)
{
    const bool stopsElsewhere =
        actual.Verdict != ReservedRangeVerdict::Reserved &&
        stopAt != AnyBase && actual.Region.Base != stopAt;
    if(actual.Verdict != expected || stopsElsewhere)
    {
        std::fprintf(stderr,
                     "system memory arena: %s failed (verdict %d, base 0x%08X)\n",
                     name, static_cast<int>(actual.Verdict), actual.Region.Base);
        return false;
    }
    return true;
}

#ifdef _WIN32
bool QueryWin32(void* /*context*/, std::uint32_t address, MemoryRegion* region)
{
    MEMORY_BASIC_INFORMATION info;
    if(VirtualQuery(reinterpret_cast<const void*>(address), &info,
                    sizeof(info)) != sizeof(info))
    {
        return false;
    }
    *region = { static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(info.BaseAddress)),
                static_cast<std::uint32_t>(info.RegionSize), info.State,
                info.Protect, info.Type };
    return true;
}

#endif
} // namespace

int main()
{
    using cxbx::core::CheckReservedRange;
    using cxbx::core::ReservedRangeCheck;

    // The launcher's shape: one reservation over the whole arena.
    {
        Script script{ { Reserved(Base, Limit - Base) } };
        if(!Expect("single reservation", ReservedRangeVerdict::Reserved,
                   CheckReservedRange(Base, Limit, QueryScript, &script)))
            return 1;
    }

    // Separate reserved chunks still cover every page for diagnostics.
    {
        Script script{ { Reserved(Base, Chunk), Reserved(Base + Chunk, Chunk),
                         Reserved(Base + 2 * Chunk, Limit - Base - 2 * Chunk) } };
        if(!Expect("chunked reservation", ReservedRangeVerdict::Reserved,
                   CheckReservedRange(Base, Limit, QueryScript, &script)))
            return 1;
    }

    // What this machine's loader mapped into the arena: a reserved range
    // up to the shim database, the mapped database, then free space.
    {
        Script script{ { Reserved(Base, 0xEFD60000u - Base),
                         { 0xEFD60000u, 0x195000, MemoryCommit, 0x2, MemoryMapped },
                         { 0xEFEF5000u, 0x10B000, MemoryFree, 0, 0 } } };
        if(!Expect("mapped shim database", ReservedRangeVerdict::Blocking,
                   CheckReservedRange(Base, Limit, QueryScript, &script),
                   0xEFD60000u))
            return 1;
    }

    // A free gap: the range was never reserved as a whole.
    {
        Script script{ { Reserved(Base, Chunk), { Base + Chunk, 0x1000, MemoryFree, 0, 0 } } };
        if(!Expect("free gap", ReservedRangeVerdict::Blocking,
                   CheckReservedRange(Base, Limit, QueryScript, &script),
                   Base + Chunk))
            return 1;
    }

    // Pages already committed inside it are not the launcher's reservation.
    {
        Script script{ { Reserved(Base, 0x10000), { Base + 0x10000, 0x10000, MemoryCommit, 0x4, MemoryPrivate }, Reserved(Base + 0x20000, Limit - Base - 0x20000) } };
        if(!Expect("committed block", ReservedRangeVerdict::Blocking,
                   CheckReservedRange(Base, Limit, QueryScript, &script),
                   Base + 0x10000))
            return 1;
    }

    {
        const auto skipsPage = [](void*, std::uint32_t address, MemoryRegion* region)
        {
            *region = Reserved(address + 4096, Chunk);
            return true;
        };
        if(!Expect("skipped page", ReservedRangeVerdict::Unqueryable,
                   CheckReservedRange(Base, Limit, skipsPage, nullptr), Base) ||
           !Expect("empty range", ReservedRangeVerdict::Unqueryable,
                   CheckReservedRange(Base, Base, skipsPage, nullptr), Base))
            return 1;
    }

    // A query that fails, or a region without size, must not loop.
    {
        Script script{ { Reserved(Base, Chunk) } };
        if(!Expect("query failure", ReservedRangeVerdict::Unqueryable,
                   CheckReservedRange(Base, Limit, QueryScript, &script),
                   Base + Chunk))
            return 1;
    }
    {
        Script script{ { Reserved(Base, 0) } };
        if(!Expect("zero-size region", ReservedRangeVerdict::Unqueryable,
                   CheckReservedRange(Base, Limit, QueryScript, &script), Base))
            return 1;
    }

#ifdef _WIN32
    // Against the real address space: a reservation qualifies, a committed
    // page inside it does not, and released space is merely free.
    {
        constexpr std::uint32_t ProbeBase = 0x70000000u;
        constexpr std::uint32_t ProbeSize = 4u * 1024u * 1024u;
        if(VirtualAlloc(reinterpret_cast<void*>(ProbeBase), ProbeSize, MEM_RESERVE,
                        PAGE_NOACCESS) == nullptr)
        {
            std::fprintf(stderr, "system memory arena: probe reservation failed\n");
            return 1;
        }
        const ReservedRangeCheck reserved =
            CheckReservedRange(ProbeBase, ProbeBase + ProbeSize, QueryWin32, nullptr);
        const bool wasReserved = Expect("win32 reservation", ReservedRangeVerdict::Reserved, reserved);

        void* committed = VirtualAlloc(reinterpret_cast<void*>(ProbeBase + 0x10000), 0x1000,
                                       MEM_COMMIT, PAGE_READWRITE);
        const ReservedRangeCheck blocking =
            CheckReservedRange(ProbeBase, ProbeBase + ProbeSize, QueryWin32, nullptr);
        const bool wasBlocking =
            Expect("win32 committed page", ReservedRangeVerdict::Blocking, blocking,
                   ProbeBase + 0x10000);

        VirtualFree(reinterpret_cast<void*>(ProbeBase), 0, MEM_RELEASE);
        const ReservedRangeCheck released =
            CheckReservedRange(ProbeBase, ProbeBase + ProbeSize, QueryWin32, nullptr);
        const bool wasFree =
            Expect("win32 released range", ReservedRangeVerdict::Blocking, released);

        if(!wasReserved || committed == nullptr || !wasBlocking || !wasFree)
            return 1;
    }

#endif
    std::puts("system memory arena: reserved-range check verified");
    return 0;
}
