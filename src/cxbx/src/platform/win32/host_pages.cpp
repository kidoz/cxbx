// SPDX-License-Identifier: MIT
#include "host_pages.h"

#include <windows.h>

namespace cxbx::kernel::host
{
static_assert(page::NoAccess == PAGE_NOACCESS && page::ReadOnly == PAGE_READONLY &&
              page::ReadWrite == PAGE_READWRITE && page::Execute == PAGE_EXECUTE &&
              page::ExecuteRead == PAGE_EXECUTE_READ && page::ExecuteReadWrite == PAGE_EXECUTE_READWRITE &&
              page::NoCache == PAGE_NOCACHE && page::WriteCombine == PAGE_WRITECOMBINE);

std::byte* ReservePages(std::size_t bytes, void* exact, ReservationSource source)
{
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    if(system.dwPageSize != page::Size ||
       reinterpret_cast<std::uintptr_t>(exact) % system.dwAllocationGranularity)
        return nullptr;
    if(source == ReservationSource::Launcher)
    {
        // Only a successful handoff from the suspended child's launcher may
        // adopt a mapping. Reject partial, larger or split reservations.
        MEMORY_BASIC_INFORMATION region{};
        if(!exact || VirtualQuery(exact, &region, sizeof(region)) != sizeof(region) ||
           region.AllocationBase != exact || region.BaseAddress != exact || region.RegionSize != bytes ||
           region.State != MEM_RESERVE || region.Type != MEM_PRIVATE || region.AllocationProtect != PAGE_NOACCESS)
            return nullptr;
        MEMORY_BASIC_INFORMATION next{};
        const auto limit = reinterpret_cast<std::uintptr_t>(exact) + bytes;
        if(VirtualQuery(reinterpret_cast<void*>(limit), &next, sizeof(next)) == sizeof(next) &&
           next.AllocationBase == exact)
            return nullptr;
        return static_cast<std::byte*>(exact);
    }
    return static_cast<std::byte*>(VirtualAlloc(exact, bytes, MEM_RESERVE, PAGE_NOACCESS));
}

bool ReleasePages(void* base, std::size_t)
{
    return VirtualFree(base, 0, MEM_RELEASE) != FALSE;
}

bool CommitPages(void* address, std::size_t bytes, std::uint32_t protection)
{
    return VirtualAlloc(address, bytes, MEM_COMMIT, protection) == address;
}

bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection)
{
    DWORD old = 0;
    return VirtualProtect(address, bytes, protection, &old) != FALSE;
}

bool DecommitPages(void* address, std::size_t bytes)
{
    return VirtualFree(address, bytes, MEM_DECOMMIT) != FALSE;
}
} // namespace cxbx::kernel::host
