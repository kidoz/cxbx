// SPDX-License-Identifier: MIT
#include "host_pages.h"

#include <windows.h>

namespace cxbx::kernel::host
{
static_assert(page::NoAccess == PAGE_NOACCESS && page::ReadOnly == PAGE_READONLY &&
              page::ReadWrite == PAGE_READWRITE && page::Execute == PAGE_EXECUTE &&
              page::ExecuteRead == PAGE_EXECUTE_READ && page::ExecuteReadWrite == PAGE_EXECUTE_READWRITE &&
              page::NoCache == PAGE_NOCACHE && page::WriteCombine == PAGE_WRITECOMBINE);

bool BackGuestPages(void* address, std::size_t bytes) noexcept
{
    if(!address || !bytes || bytes > UINTPTR_MAX - reinterpret_cast<std::uintptr_t>(address))
    {
        return false;
    }
    // A native title can supply a subrange of the launcher's reservation.
    return VirtualAlloc(address, bytes, MEM_COMMIT, PAGE_READWRITE) ||
           VirtualAlloc(address, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}

MappedRegion QueryRegion(std::uintptr_t address) noexcept
{
    MEMORY_BASIC_INFORMATION region{};
    if(VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) != sizeof(region) ||
       region.State != MEM_COMMIT || !region.Protect || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
    {
        return {};
    }
    const auto flags = region.Protect & page::AccessMask;
    const bool writable = flags == PAGE_READWRITE || flags == PAGE_WRITECOPY ||
                          flags == PAGE_EXECUTE_READWRITE || flags == PAGE_EXECUTE_WRITECOPY;
    const bool executable = flags == PAGE_EXECUTE || flags == PAGE_EXECUTE_READ ||
                            flags == PAGE_EXECUTE_READWRITE || flags == PAGE_EXECUTE_WRITECOPY;
    return { reinterpret_cast<std::uintptr_t>(region.BaseAddress), region.RegionSize, writable,
             executable, writable || flags == PAGE_READONLY || flags == PAGE_EXECUTE_READ,
             region.Type == MEM_IMAGE, reinterpret_cast<std::uintptr_t>(region.AllocationBase) };
}

bool ReadBytes(const void* source, void* destination, std::size_t bytes) noexcept
{
    SIZE_T copied = 0;
    return ReadProcessMemory(GetCurrentProcess(), source, destination, bytes, &copied) && copied == bytes;
}

std::byte* AllocatePages(std::size_t bytes, std::uint32_t protection)
{
    if(!bytes || bytes % page::Size || bytes > UINT32_MAX || !page::ValidProtection(protection))
    {
        return nullptr;
    }
    return static_cast<std::byte*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, protection));
}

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

bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection, std::uint32_t* previous)
{
    DWORD old = 0;
    if(!VirtualProtect(address, bytes, protection, &old))
    {
        return false;
    }
    if(previous)
    {
        *previous = old;
    }
    return true;
}

bool FlushCode(void* address, std::size_t bytes) noexcept
{
    return FlushInstructionCache(GetCurrentProcess(), address, bytes) != FALSE;
}

bool DecommitPages(void* address, std::size_t bytes)
{
    return VirtualFree(address, bytes, MEM_DECOMMIT) != FALSE;
}
} // namespace cxbx::kernel::host
