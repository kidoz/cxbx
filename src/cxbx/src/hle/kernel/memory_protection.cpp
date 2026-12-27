// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->memory_protection.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#include "memory_protection.h"
#include "contiguous_memory.h"
#include "core/trace.h"
#include "host_pages.h"
#include "system_memory_reservation.h"
#include "win32/native_memory.h"

#include <cstdio>

namespace hostPages = cxbx::kernel::host;

struct EmuIoSpaceMapping
{
    PVOID Address;
    ULONG Size;
    ULONG PhysicalAddress;
    ULONG Protect;
    bool OwnsAllocation;
};

static EmuIoSpaceMapping g_EmuIoSpaceMappings[64] = {};
static constexpr ULONG EmuMmioPassthroughBase = 0xF0000000;
static constexpr NTSTATUS InvalidParameter = static_cast<NTSTATUS>(0xC000000Du);
static constexpr NTSTATUS Unsuccessful = static_cast<NTSTATUS>(0xC0000001u);

static bool EmuIsValidSystemMemoryProtect(ULONG Protect)
{
    return cxbx::kernel::page::ValidProtection(Protect);
}

static bool EmuAddressRangeContains(PVOID BaseAddress, ULONG Size, PVOID Address)
{
    const ULONG_PTR Base = (ULONG_PTR)BaseAddress;
    const ULONG_PTR End = Base + Size;
    const ULONG_PTR Value = (ULONG_PTR)Address;

    return Base != 0 && End >= Base && Value >= Base && Value < End;
}

static EmuIoSpaceMapping* EmuFindIoSpaceMapping(PVOID Address)
{
    for(auto& mapping : g_EmuIoSpaceMappings)
    {
        if(EmuAddressRangeContains(mapping.Address, mapping.Size, Address))
        {
            return &mapping;
        }
    }

    return NULL;
}

static bool EmuTrackIoSpaceMapping(PVOID Address, ULONG Size, ULONG PhysicalAddress, ULONG Protect, bool OwnsAllocation)
{
    if(Address == NULL || Size == 0)
    {
        return false;
    }

    for(auto& mapping : g_EmuIoSpaceMappings)
    {
        if(!mapping.Address)
        {
            mapping = { Address, EmuRoundToPageSize(Size), PhysicalAddress, Protect, OwnsAllocation };
            return true;
        }
    }

    printf("EmuKrnl (0x%X): MmMapIoSpace mapping table full for physical=0x%.08lX size=0x%.08lX.\n",
           cxbx::trace::HostThreadId(), PhysicalAddress, Size);
    return false;
}

NTSTATUS EmuProtectVirtualMemory(PVOID BaseAddress, ULONG NumberOfBytes, ULONG NewProtect, PULONG OldProtect)
{
    if(BaseAddress == NULL || NumberOfBytes == 0 || !EmuIsValidSystemMemoryProtect(NewProtect))
    {
        return InvalidParameter;
    }

    EmuIoSpaceMapping* Mapping = EmuFindIoSpaceMapping(BaseAddress);
    if(Mapping != NULL && (ULONG_PTR)Mapping->Address >= EmuMmioPassthroughBase)
    {
        if(OldProtect != NULL)
        {
            *OldProtect = Mapping->Protect;
        }

        Mapping->Protect = NewProtect;
        return 0;
    }

    const auto address = reinterpret_cast<ULONG>(BaseAddress);
    if(EmuSystemArena().Owns(address))
    {
        std::uint32_t previous = 0;
        if(!EmuSystemArena().Protect(address, NumberOfBytes, NewProtect, previous))
        {
            return Unsuccessful;
        }
        if(OldProtect)
        {
            *OldProtect = previous;
        }
        return 0;
    }

    std::uint32_t PreviousProtect{};
    if(!cxbx::kernel::host::ProtectPages(BaseAddress, NumberOfBytes, NewProtect, &PreviousProtect))
    {
        return Unsuccessful;
    }

    if(OldProtect != NULL)
    {
        *OldProtect = PreviousProtect;
    }

    if(Mapping != NULL)
    {
        Mapping->Protect = NewProtect;
    }

    return 0;
}

ULONG EmuQueryAddressProtect(PVOID VirtualAddress)
{
    EmuIoSpaceMapping* Mapping = EmuFindIoSpaceMapping(VirtualAddress);
    if(Mapping != NULL)
    {
        return Mapping->Protect;
    }

    const auto address = reinterpret_cast<ULONG>(VirtualAddress);
    if(EmuSystemArena().Owns(address))
    {
        return EmuSystemArena().Protection(address);
    }

    MEMORY_BASIC_INFORMATION MemoryInfo;
    if(!cxbx::platform::QueryVirtual(VirtualAddress, MemoryInfo))
    {
        return 0;
    }

    return MemoryInfo.Protect;
}

void* EmuMapIoSpace(ULONG PhysicalAddress, ULONG NumberOfBytes, ULONG Protect, bool& OwnsAllocation)
{
    PVOID Result = NULL;
    OwnsAllocation = false;

    if(NumberOfBytes != 0 && EmuIsValidSystemMemoryProtect(Protect))
    {
        ULONG HostAddress = EmuContiguousHostFromPhysical(PhysicalAddress);
        if(HostAddress != 0)
        {
            Result = (PVOID)(::ULONG_PTR)HostAddress;
        }
        else if(PhysicalAddress >= EmuMmioPassthroughBase)
        {
            Result = (PVOID)(::ULONG_PTR)PhysicalAddress;
        }
        else
        {
            Result = hostPages::AllocatePages(EmuRoundToPageSize(NumberOfBytes), Protect);
            OwnsAllocation = Result != NULL;
        }

        if(!EmuTrackIoSpaceMapping(Result, NumberOfBytes, PhysicalAddress, Protect, OwnsAllocation) && OwnsAllocation)
        {
            hostPages::ReleasePages(Result, EmuRoundToPageSize(NumberOfBytes));
            Result = nullptr;
        }
    }

    return Result;
}

bool EmuUnmapIoSpace(void* BaseAddress)
{
    EmuIoSpaceMapping* Mapping = EmuFindIoSpaceMapping(BaseAddress);
    bool Freed = false;

    if(Mapping != NULL)
    {
        if(Mapping->OwnsAllocation && Mapping->Address != NULL)
        {
            Freed = hostPages::ReleasePages(Mapping->Address, Mapping->Size);
        }

        *Mapping = {};
    }

    return Freed;
}

bool EmuQueryIoSpace(void* address, MEMORY_BASIC_INFORMATION& info)
{
    const auto* mapping = EmuFindIoSpaceMapping(address);
    if(!mapping)
    {
        return false;
    }
    info.BaseAddress = mapping->Address;
    info.AllocationBase = mapping->Address;
    info.AllocationProtect = mapping->Protect;
    info.RegionSize = mapping->Size;
    info.State = MEM_COMMIT;
    info.Protect = mapping->Protect;
    info.Type = MEM_PRIVATE;
    return true;
}
