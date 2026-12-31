// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->contiguous_memory.cpp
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
#include "contiguous_memory.h"
#include "memory_protection.h"
#include "core/trace.h"
#include "core/xbox_memory.h"
#include "framebuffer_dump.h"
#include "host_pages.h"
#include "shared_runtime_state.h"
#include "win32/native_memory.h"
#include "../runtime/contiguous_alias.h"
#include "../runtime/runtime_options.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

struct EmuContiguousMemoryAllocation
{
    PVOID Address;
    ULONG Size;
    ULONG PhysicalAddress;
};

// Fake physical addresses for standalone fallback allocations. Keep
// the arena ABOVE every identity-mapped guest address (XBE image, 16 MiB
// guest low window) but below the 64 MiB Xbox RAM ceiling: a fake range that
// overlaps real guest addresses makes the reverse map hijack them -- EvoX's
// OHCI driver DMA-targeted its descriptor buffer at identity physical
// 0x594F1C and the old 0x00100000-based arena redirected the device's write
// into an unrelated allocation (and NFS Underground's GPU-idle poll of
// "physical" 0x00100410 was the same collision from the other side).
static ULONG g_EmuNextContiguousPhysicalAddress = 0x02000000;
// Some native D3D clients reconstruct a CPU pointer from the low 28
// bits of a resource. Back overflow allocations in the identity window
// itself so bulk writes (including MMX video conversion) need no traps.
static constexpr ULONG EmuPhysicalAliasBase = cxbx::runtime::alias::MapBase;
static constexpr ULONG EmuAliasBegin = cxbx::runtime::alias::HostBegin;
static constexpr ULONG EmuAliasEnd = cxbx::runtime::alias::HostEnd;
static bool EmuIsContiguousAlias(ULONG Address)
{
    return cxbx::runtime::Current().profile.contiguousAlias && cxbx::runtime::alias::ContainsHost(Address);
}

// Leave the first MiB for page zero and the synthesized kernel image.
static constexpr ULONG EmuDmaBegin = 0x00100000;
static constexpr ULONG EmuDmaLimit = 0x01000000;
static bool EmuIsDmaWindow(ULONG Address)
{
    return Address >= EmuPhysicalAliasBase + EmuDmaBegin && Address < EmuPhysicalAliasBase + EmuDmaLimit;
}

static std::mutex g_EmuContiguousAllocationMutex;
// Texture and palette allocations can occupy a single page each. Keep a
// slot per possible page and index low host addresses directly for NV2A.
static constexpr ULONG EmuContiguousPageCount = EmuXboxPhysicalMemoryBytes / EmuPageSize;
static EmuContiguousMemoryAllocation g_EmuContiguousMemoryAllocations[EmuContiguousPageCount] = {};
static EmuContiguousMemoryAllocation* g_EmuLowContiguousPages[EmuContiguousPageCount] = {};
static EmuContiguousMemoryAllocation* g_EmuAliasPages[(EmuAliasEnd - EmuAliasBegin) / EmuPageSize] = {};
static ULONG g_EmuContiguousHighWater = 0;

static void EmuIndexContiguousPages(ULONG Base, ULONG Size, EmuContiguousMemoryAllocation* Entry)
{
    if(EmuIsContiguousAlias(Base) && Size <= EmuAliasEnd - Base)
    {
        for(ULONG Offset = 0; Offset < Size; Offset += EmuPageSize)
        {
            g_EmuAliasPages[(Base - EmuAliasBegin + Offset) / EmuPageSize] = Entry;
        }
    }
    else if(Base < EmuXboxPhysicalMemoryBytes && Size <= EmuXboxPhysicalMemoryBytes - Base)
    {
        for(ULONG Offset = 0; Offset < Size; Offset += EmuPageSize)
        {
            g_EmuLowContiguousPages[(Base + Offset) / EmuPageSize] = Entry;
        }
    }
}

static void EmuTrackContiguousMemoryAllocation(PVOID Address, ULONG Size)
{
    if(Address == NULL)
    {
        return;
    }

    for(ULONG i = 0; i < EmuContiguousPageCount; ++i)
    {
        if(g_EmuContiguousMemoryAllocations[i].Address != NULL)
        {
            continue;
        }

        g_EmuContiguousMemoryAllocations[i].Address = Address;
        g_EmuContiguousMemoryAllocations[i].Size = Size;
        // Keep the existing fallback address sequence. For low pages, DMA
        // and the direct alias must agree even after alignment gaps or reuse.
        g_EmuContiguousMemoryAllocations[i].PhysicalAddress =
            (ULONG)Address < EmuXboxPhysicalMemoryBytes ? (ULONG)Address : g_EmuNextContiguousPhysicalAddress;
        const ULONG Host = reinterpret_cast<ULONG>(Address);
        if(EmuIsContiguousAlias(Host) || EmuIsDmaWindow(Host))
        {
            g_EmuContiguousMemoryAllocations[i].PhysicalAddress = Host - EmuPhysicalAliasBase;
        }
        g_EmuNextContiguousPhysicalAddress += EmuRoundToPageSize(Size);
        EmuIndexContiguousPages((ULONG)Address, Size, &g_EmuContiguousMemoryAllocations[i]);
        if(i >= g_EmuContiguousHighWater)
        {
            g_EmuContiguousHighWater = i + 1;
        }
        if(Size >= 0x00040000)
        {
            printf("EmuKrnl (0x%X): large contiguous alloc size=0x%.08lX (%lu KiB) -> 0x%.08lX\n",
                   cxbx::trace::HostThreadId(), Size, Size / 1024, Host);
            fflush(stdout);
            cxbx::kernel::TrackFramebuffer(Address, Size);
        }
        return;
    }

    printf("EmuKrnl (0x%X): contiguous allocation tracker exhausted for 0x%.08lX (%lu bytes).\n",
           cxbx::trace::HostThreadId(), (ULONG)Address, Size);
    fflush(stdout);
}

// Allocate contiguous "physical" memory from the low Xbox-RAM window the launcher
// reserved in this process (below 0x04000000). Keeping these below 64 MiB makes
// the host pointer equal the Xbox physical address in its low 28 bits -- the
// invariant the NV2A DMA engine and nxdk pbkit assume when they program and
// then poll pushbuffer/surface addresses. The window is not fixed at
// 0x01000000: a title image can itself cover that address (Samurai Shodown V's
// .data section spans past it), so the launcher reserves the largest free span
// in the range and publishes it through shared state. Use fresh pages first,
// then search the page index for holes before falling back to host memory.
static cxbx::XboxRamWindow& EmuXboxRamWindow()
{
    static cxbx::XboxRamWindow window = []
    {
        std::uint32_t base = 0, bytes = 0;
        cxbx::platform::GetSharedContiguousWindow(base, bytes);
        // Keep fixed guest virtual allocations inside the shared mapping,
        // outside the span used for GPU buffers.
        const auto start = cxbx::runtime::Current().profile.contiguousStart;
        if(base < start)
        {
            if(start - base >= bytes)
                return cxbx::XboxRamWindow(0, 0);
            bytes -= start - base;
            base = start;
        }
        return cxbx::XboxRamWindow(base, bytes);
    }();
    return window;
}

namespace hostPages = cxbx::kernel::host;

static void* EmuAllocateContiguousLow(ULONG Size, ULONG Alignment)
{
    auto& window = EmuXboxRamWindow();
    const auto& profile = cxbx::runtime::Current().profile;
    const auto searchSize = profile.ContiguousSearchSize(Size);
    auto Base = profile.contiguousTop
                    ? window.FindDescending(g_EmuLowContiguousPages, searchSize, Alignment, profile.contiguousTop,
                                            profile.PreferredContiguousBase(Size))
                    : window.Find(g_EmuLowContiguousPages, Size, Alignment);
    // Placement is a preference. A fragmented arena can still satisfy
    // the header alone. Only commit and track the guest's actual request.
    if(!Base && searchSize != Size)
        Base = window.FindDescending(g_EmuLowContiguousPages, Size, Alignment, profile.contiguousTop);
    if(!Base)
    {
        return nullptr;
    }
    void* p = reinterpret_cast<void*>(Base);
    if(!hostPages::CommitPages(p, Size, cxbx::kernel::page::ReadWrite))
    {
        // Ran past the launcher's reservation (or it was never made); stop trying.
        window.Exhaust();
        return NULL;
    }

    if(window.Reused(Base))
    {
        // Free leaves pages committed for outstanding I/O. A new owner
        // must see the same zeroed contents as a fresh commit.
        memset(p, 0, Size);
    }
    window.Commit(Base, Size);
    return p;
}

// SEC_RESERVE views stay committed when freed. Use the allocation index
// for ownership and clear pages before handing them to the next owner.
static void* EmuAllocateSharedOverflow(ULONG size, ULONG alignment)
{
    const ULONG step = std::max<ULONG>(alignment, EmuPageSize);
    if(size % EmuPageSize || (step & (step - 1)) != 0)
    {
        return nullptr;
    }
    constexpr auto limit = std::size(g_EmuAliasPages);
    const auto page = cxbx::FindFreeXboxPages(g_EmuAliasPages, 0, limit, size / EmuPageSize, step / EmuPageSize);
    if(page == limit)
    {
        return nullptr;
    }
    auto* address = reinterpret_cast<void*>(EmuAliasBegin + page * EmuPageSize);
    if(!hostPages::CommitPages(address, size, cxbx::kernel::page::ReadWrite))
    {
        return nullptr;
    }
    memset(address, 0, size);
    return address;
}

void* EmuAllocateContiguous(ULONG Size, ULONG Alignment,
                            ULONG Lowest, ULONG Highest)
{
    const std::lock_guard<std::mutex> Lock(g_EmuContiguousAllocationMutex);
    // Visibility reports have only 24 offset bits. The normal Xbox RAM
    // arena starts at 16 MiB, so use the launcher's reserved identity view.
    if(Highest < EmuDmaLimit)
    {
        const ULONG Step = std::max<ULONG>(Alignment, EmuPageSize);
        if(Size == 0 || Highest < Size - 1 || (Step & (Step - 1)) != 0)
        {
            return nullptr;
        }
        const ULONG First = std::max<ULONG>(Lowest, EmuDmaBegin);
        const ULONG Last = (Highest - (Size - 1)) & ~(Step - 1);
        for(ULONG Base = Last; Base >= First; Base -= Step)
        {
            void* Candidate = reinterpret_cast<void*>(EmuPhysicalAliasBase + Base);
            MEMORY_BASIC_INFORMATION Memory{};
            if(!cxbx::platform::QueryVirtual(Candidate, Memory) ||
               Memory.State != MEM_RESERVE || Memory.RegionSize < Size ||
               Memory.AllocationBase != reinterpret_cast<void*>(EmuPhysicalAliasBase))
            {
                continue;
            }
            if(hostPages::CommitPages(Candidate, Size, cxbx::kernel::page::ReadWrite))
            {
                EmuTrackContiguousMemoryAllocation(Candidate, Size);
                return Candidate;
            }
        }
        return nullptr;
    }
    void* Address = EmuAllocateContiguousLow(Size, Alignment);
    const auto& profile = cxbx::runtime::Current().profile;
    const bool overflow = !Address && profile.contiguousAlias && Size <= EmuAliasEnd - EmuAliasBegin &&
                          Alignment <= EmuAliasEnd - EmuAliasBegin;
    if(overflow && profile.sharedOverflow)
    {
        Address = EmuAllocateSharedOverflow(Size, Alignment);
    }
    else if(overflow)
    {
        const ULONG Step = std::max<ULONG>(Alignment, 0x10000);
        for(ULONG Base = EmuAliasBegin; Base <= EmuAliasEnd - Size; Base += Step)
        {
            MEMORY_BASIC_INFORMATION Memory{};
            void* Candidate = reinterpret_cast<void*>(Base);
            // A shared RAM view splits the launcher's physical fence. Its
            // trailing reservation begins immediately after the mapped view.
            if(!cxbx::platform::QueryVirtual(Candidate, Memory) ||
               Memory.State != MEM_RESERVE ||
               (Memory.AllocationBase != reinterpret_cast<void*>(EmuPhysicalAliasBase) &&
                Memory.AllocationBase != reinterpret_cast<void*>(EmuPhysicalAliasBase + EmuXboxRamWindow().Limit())) ||
               Size > Memory.RegionSize - (Base - reinterpret_cast<ULONG>(Memory.BaseAddress)))
            {
                continue;
            }
            if(hostPages::CommitPages(Candidate, Size, cxbx::kernel::page::ReadWrite))
            {
                Address = Candidate;
                break;
            }
        }
    }
    if(Address == NULL)
    {
        // Contiguous allocations remain page-aligned after the low Xbox-RAM
        // arena is exhausted. Plain new[] only guarantees fundamental
        // alignment on 32-bit Windows, which is insufficient for guest SSE
        // data and the kernel's page-aligned contiguous-memory contract.
        Address = hostPages::AllocatePages(Size, cxbx::kernel::page::ReadWrite);
    }
    EmuTrackContiguousMemoryAllocation(Address, Size);
    return Address;
}

// True for blocks committed inside the shared low Xbox-RAM reservation. They
// cannot be released individually; only fallback allocations are standalone
// page reservations.
static bool EmuIsLowXboxRam(PVOID Address)
{
    const ULONG Value = (ULONG)Address;
    // Also protect image memory above 0x01000000. It can
    // live between there and the reserved window (a title whose .data spans
    // past 0x01000000), and such pointers must never reach VirtualFree.
    return EmuXboxRamWindow().Shared(Value) ||
           (Value >= cxbx::XboxRamWindow::Begin && Value < EmuXboxRamWindow().Limit());
}

// Allocate and register contiguous memory while the caller is already in host
// FS context. Bootstrap code uses this for kernel-owned data that the guest is
// expected to release through MmFreeContiguousMemory.
extern "C" PVOID EmuAllocateContiguousMemoryHost(ULONG NumberOfBytes, ULONG Alignment)
{
    const ULONG AllocationSize = EmuRoundToPageSize(NumberOfBytes);
    if(AllocationSize == 0)
    {
        return NULL;
    }

    return EmuAllocateContiguous(AllocationSize, Alignment);
}

static PVOID EmuResolveContiguousMemoryAllocation(PVOID Address)
{
    const ULONG Value = (ULONG)Address;

    for(ULONG i = 0; i < g_EmuContiguousHighWater;
        i++)
    {
        if((ULONG)g_EmuContiguousMemoryAllocations[i].Address == Value)
        {
            return Address;
        }
    }

    const ULONG AliasClass = Value & 0xF0000000;
    if(AliasClass != 0x80000000 && AliasClass != 0xF0000000)
    {
        return NULL;
    }

    const ULONG AliasOffset = Value & 0x0FFFFFFFu;
    for(ULONG i = 0; i < g_EmuContiguousHighWater;
        i++)
    {
        EmuContiguousMemoryAllocation* Allocation =
            &g_EmuContiguousMemoryAllocations[i];
        if((ULONG)Allocation->Address == AliasOffset ||
           (AliasClass == 0x80000000 &&
            Allocation->PhysicalAddress == AliasOffset))
        {
            return Allocation->Address;
        }
    }

    return NULL;
}

static void EmuUntrackContiguousMemoryAllocation(PVOID Address)
{
    if(Address == NULL)
    {
        return;
    }

    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        if(g_EmuContiguousMemoryAllocations[i].Address != Address)
        {
            continue;
        }

        if(g_EmuContiguousMemoryAllocations[i].Size == cxbx::kernel::FramebufferBytes)
        {
            cxbx::kernel::RetireFramebuffer(Address);
        }
        EmuIndexContiguousPages((ULONG)Address, g_EmuContiguousMemoryAllocations[i].Size, nullptr);
        g_EmuContiguousMemoryAllocations[i].Address = NULL;
        g_EmuContiguousMemoryAllocations[i].Size = 0;
        g_EmuContiguousMemoryAllocations[i].PhysicalAddress = 0;
        return;
    }
}

ULONG EmuQueryContiguousMemoryPhysicalAddress(PVOID Address)
{
    const ULONG Value = (ULONG)Address;

    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        const ULONG Base = (ULONG)g_EmuContiguousMemoryAllocations[i].Address;
        const ULONG Size = g_EmuContiguousMemoryAllocations[i].Size;

        if(Base != 0 && Value >= Base && Value < Base + Size)
        {
            return g_EmuContiguousMemoryAllocations[i].PhysicalAddress + (Value - Base);
        }
    }

    return 0;
}

ULONG EmuQueryContiguousMemoryAllocationSize(PVOID Address)
{
    const ULONG Value = (ULONG)Address;

    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        const ULONG Base = (ULONG)g_EmuContiguousMemoryAllocations[i].Address;
        const ULONG Size = g_EmuContiguousMemoryAllocations[i].Size;

        if(Base != 0 && Value >= Base && Value < Base + Size)
        {
            return Size - (Value - Base);
        }
    }

    return 0;
}

// ---------------------------------------------------------------------------
// Bridges for the NV2A model (emulation_runtime.cpp). In this HLE emulator the guest programs
// the NV2A with raw host pointers into MmAllocateContiguousMemory blocks (the
// pushbuffer PUT, texture offsets), so the NV2A pusher/texture code reads guest
// data straight from host memory. These let it find the enclosing block base
// (a pushbuffer's start, given its end) and reverse a fake "physical" address
// back to its host pointer, for titles that go through MmGetPhysicalAddress.
// ---------------------------------------------------------------------------
extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize)
{
    if(HostAddress < EmuXboxPhysicalMemoryBytes || EmuIsContiguousAlias(HostAddress))
    {
        const auto* Entry = HostAddress < EmuXboxPhysicalMemoryBytes
                                ? g_EmuLowContiguousPages[HostAddress / EmuPageSize]
                                : g_EmuAliasPages[(HostAddress - EmuAliasBegin) / EmuPageSize];
        if(Entry == nullptr)
        {
            return 0;
        }
        if(BlockSize != nullptr)
        {
            *BlockSize = Entry->Size;
        }
        return (ULONG)Entry->Address;
    }
    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        const ULONG Base = (ULONG)g_EmuContiguousMemoryAllocations[i].Address;
        const ULONG Size = g_EmuContiguousMemoryAllocations[i].Size;

        if(Base != 0 && HostAddress >= Base && HostAddress < Base + Size)
        {
            if(BlockSize != NULL)
            {
                *BlockSize = Size;
            }
            return Base;
        }
    }

    return 0;
}

extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress)
{
    if(cxbx::runtime::Current().profile.contiguousAlias && cxbx::runtime::alias::ContainsPhysical(PhysicalAddress))
    {
        const ULONG Host = PhysicalAddress + EmuPhysicalAliasBase;
        return EmuContiguousBlockBase(Host, nullptr) != 0 ? Host : 0;
    }
    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        const ULONG Base = (ULONG)g_EmuContiguousMemoryAllocations[i].Address;
        const ULONG Phys = g_EmuContiguousMemoryAllocations[i].PhysicalAddress;
        const ULONG Size = g_EmuContiguousMemoryAllocations[i].Size;

        // Resource headers carry the NV2A's 64 MiB physical alias, while the
        // allocation tracker is monotonic so it can describe allocations made
        // after the first aperture. Compare in the Xbox physical address space
        // rather than treating the alias as a host virtual address.
        std::size_t Offset = 0;
        if(Base != 0 && !EmuIsContiguousAlias(Base) &&
           cxbx::XboxPhysicalSpanOffset(PhysicalAddress, Phys, Size, 1, Offset))
        {
            return Base + static_cast<ULONG>(Offset);
        }
    }

    return 0;
}

ULONG EmuCommittedContiguousMemoryBytes()
{
    ULONG Total = 0;

    for(ULONG i = 0; i < g_EmuContiguousHighWater; i++)
    {
        Total += g_EmuContiguousMemoryAllocations[i].Size;
    }

    return Total;
}

bool EmuSharedXboxRam(ULONG address)
{
    return EmuXboxRamWindow().Shared(address);
}

bool EmuFreeContiguous(void* BaseAddress)
{
    PVOID AllocationAddress;
    ULONG AllocationSize;
    bool IsAlias;
    {
        const std::lock_guard<std::mutex> Lock(g_EmuContiguousAllocationMutex);
        AllocationAddress = EmuResolveContiguousMemoryAllocation(BaseAddress);
        const ULONG Host = reinterpret_cast<ULONG>(AllocationAddress);
        if(EmuIsContiguousAlias(Host) && cxbx::runtime::Current().profile.sharedOverflow)
        {
            EmuUntrackContiguousMemoryAllocation(AllocationAddress);
            return true;
        }
        IsAlias = EmuIsContiguousAlias(Host) || EmuIsDmaWindow(Host);
        AllocationSize = AllocationAddress ? EmuQueryContiguousMemoryAllocationSize(AllocationAddress) : 0;
        EmuUntrackContiguousMemoryAllocation(AllocationAddress);
    }
    if(!AllocationAddress)
    {
        return false;
    }

    if(AllocationAddress != BaseAddress)
    {
        printf("EmuKrnl (0x%X): MmFreeContiguousMemory resolved alias 0x%.08lX to 0x%.08lX.\n",
               cxbx::trace::HostThreadId(), (ULONG)BaseAddress, (ULONG)AllocationAddress);
        fflush(stdout);
    }

    if(IsAlias)
    {
        if(!hostPages::DecommitPages(AllocationAddress, AllocationSize))
        {
            printf("EmuKrnl: failed to decommit alias %p (error=%lu).\n", AllocationAddress, GetLastError());
        }
    }
    else if(EmuIsLowXboxRam(AllocationAddress))
    {
        // Deliberately keep the pages committed. Two reasons:
        // - VirtualFree(Base, 0, MEM_DECOMMIT) decommits from Base to the END
        //   of the reservation (the whole low window is ONE reservation), so
        //   it silently destroyed every live allocation above the freed one.
        // - Titles free blocks that still have fire-and-forget async reads
        //   outstanding (Turok Evolution's video teardown); the kernel's
        //   canceled-IO completion then writes the IOSB into this memory, and
        //   a decommitted page turns that into an access violation raised at
        //   the title's next syscall.
        // The window is a fixed 48 MiB arena; leaving freed pages committed
        // costs at most that.
    }
    else
    {
        if(!hostPages::ReleasePages(AllocationAddress, AllocationSize))
        {
            printf("EmuKrnl (0x%X): MmFreeContiguousMemory failed to release "
                   "fallback allocation 0x%.08lX (error=%lu).\n",
                   cxbx::trace::HostThreadId(), (ULONG)AllocationAddress,
                   GetLastError());
            fflush(stdout);
        }
    }

    return true;
}
