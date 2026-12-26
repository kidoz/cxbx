#include "emulation_runtime.h"
#include "physical_map.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" ULONG EmuContiguousBlockBase(ULONG HostAddress, ULONG* BlockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);

static const ULONG EmuPhysicalPageSize = 0x1000;
static const ULONG EmuPhysicalPageSlotCount = 4096;

struct EmuPhysicalPage
{
    ULONG Address;
    BYTE* Data;
};

static EmuPhysicalPage g_EmuPhysicalPages[EmuPhysicalPageSlotCount] = {};

bool EmuIsPhysicalMapAddress(ULONG Address)
{
    return (Address >= EmuPhysicalMapBase && Address <= EmuPhysicalMapEnd) ||
           (Address >= EmuPhysicalShadowBase && Address <= EmuPhysicalShadowEnd);
}

static ULONG EmuPhysicalMapPageAddress(ULONG Address)
{
    if(Address >= EmuPhysicalMapBase && Address <= EmuPhysicalMapEnd)
    {
        return Address;
    }

    return EmuPhysicalMapBase + (Address & EmuPhysicalRamMirrorMask);
}

static BYTE* EmuGetPhysicalPage(ULONG Address, bool Create)
{
    if(!EmuIsPhysicalMapAddress(Address))
    {
        return nullptr;
    }

    ULONG PageAddress = EmuPhysicalMapPageAddress(Address) & ~(EmuPhysicalPageSize - 1);

    for(ULONG i = 0; i < EmuPhysicalPageSlotCount; i++)
    {
        if(g_EmuPhysicalPages[i].Data != nullptr && g_EmuPhysicalPages[i].Address == PageAddress)
        {
            return g_EmuPhysicalPages[i].Data;
        }
    }

    if(!Create)
    {
        return nullptr;
    }

    for(ULONG i = 0; i < EmuPhysicalPageSlotCount; i++)
    {
        if(g_EmuPhysicalPages[i].Data == nullptr)
        {
            BYTE* Page = new(std::nothrow) BYTE[EmuPhysicalPageSize]{};
            if(!Page)
            {
                return nullptr;
            }
            g_EmuPhysicalPages[i].Address = PageAddress;
            g_EmuPhysicalPages[i].Data = Page;
            return Page;
        }
    }

    printf("Emu (0x%lX): Physical map backing exhausted at 0x%.08lX.\n",
           GetCurrentThreadId(), Address);
    fflush(stdout);

    return nullptr;
}

// Physical-map aliases in the 0x80000000 identity view frequently target real
// host contiguous allocations: the guest takes the physical address D3D stored
// in a resource, adds the identity-map base, and streams data through it
// (XGRAPHCL swizzle copies do this with MMX moves). Those bytes must land in
// the real allocation -- the NV2A model reads textures and pushbuffers through
// raw host pointers -- so resolve the alias to its host backing first; the
// shadow pool stays the fallback for unbacked physical ranges (kernel-image
// decode, the probe apertures at 0xF0000000+).
bool EmuIsWritableHostRange(ULONG Address, ULONG Size)
{
    if(Address == 0 || Size == 0 || Address + Size < Address)
    {
        return false;
    }

    const ULONG End = Address + Size;
    ULONG Current = Address;
    while(Current < End)
    {
        MEMORY_BASIC_INFORMATION Memory;
        if(VirtualQuery((const void*)(uintptr_t)Current, &Memory, sizeof(Memory)) != sizeof(Memory) ||
           Memory.State != MEM_COMMIT || (Memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }

        const DWORD Access = Memory.Protect & 0xFF;
        if(Access != PAGE_READWRITE && Access != PAGE_WRITECOPY &&
           Access != PAGE_EXECUTE_READWRITE && Access != PAGE_EXECUTE_WRITECOPY)
        {
            return false;
        }

        const ULONG RegionEnd = (ULONG)(uintptr_t)Memory.BaseAddress + (ULONG)Memory.RegionSize;
        if(RegionEnd <= Current)
        {
            return false;
        }
        Current = RegionEnd < End ? RegionEnd : End;
    }

    return true;
}

// D3D-visible resolver for physically-aliased guest pointers. A title library
// can hand a hooked D3D entry a resource pointer in the 0x8xxxxxxx alias range
// (Turok's XMV movie player does this for its video overlay surface); host
// code cannot trap-and-emulate its own dereference the way guest code can, so
// the wrapper must translate before touching any field.
extern "C" BYTE* EmuResolvePhysicalHostSpan(ULONG Address, ULONG Size)
{
    return EmuPhysicalHostSpan(Address, Size);
}

static bool IsGuestImageAddress(ULONG address)
{
    if(!g_pXbeHeader)
    {
        return false;
    }
    const ULONG base = g_pXbeHeader->dwBaseAddr;
    const ULONG end = base + g_pXbeHeader->dwSizeofImage;
    return address >= base && address < end;
}

BYTE* EmuPhysicalHostSpan(ULONG Address, ULONG Size)
{
    // Kill switch for A/B attribution: CXBX_PHYS_NO_HOST_SPAN=1 restores the
    // pure-shadow behavior so regressions can be bisected against this path.
    static const bool disabled = getenv("CXBX_PHYS_NO_HOST_SPAN") != nullptr;
    if(disabled)
    {
        return nullptr;
    }

    if(Size == 0 || Address + Size - 1 < Address)
    {
        return nullptr;
    }

    ULONG BlockSize = 0;
    if(Address >= EmuPhysicalShadowBase)
    {
        // Xbox D3D obtains a CPU-visible AGP pointer by ORing a contiguous
        // address with 0xF0000000. Heap fallback allocations preserve their
        // host low 28 bits, so recover and validate that pointer first. This
        // also covers aliases above the nominal shadow aperture, but only when
        // they resolve to real host backing; MMIO stays on its normal path.
        const ULONG HostAlias = Address & 0x0FFFFFFF;
        ULONG Base = EmuContiguousBlockBase(HostAlias, &BlockSize);
        if(Base != 0 && HostAlias + Size >= HostAlias && HostAlias + Size <= Base + BlockSize)
        {
            return (BYTE*)(uintptr_t)HostAlias;
        }

        if(!IsGuestImageAddress(HostAlias) && EmuIsWritableHostRange(HostAlias, Size))
        {
            return (BYTE*)(uintptr_t)HostAlias;
        }
    }

    if(Address < EmuPhysicalMapBase || Address > EmuPhysicalMapEnd)
    {
        return nullptr;
    }

    ULONG Physical = Address - EmuPhysicalMapBase;
    ULONG Base = EmuContiguousBlockBase(Physical, &BlockSize);

    if(Base != 0 && Physical + Size <= Base + BlockSize)
    {
        return (BYTE*)(uintptr_t)Physical;
    }

    ULONG Host = EmuContiguousHostFromPhysical(Physical);
    if(Host != 0)
    {
        Base = EmuContiguousBlockBase(Host, &BlockSize);
        if(Base != 0 && Host + Size <= Base + BlockSize)
        {
            return (BYTE*)(uintptr_t)Host;
        }
    }

    // Oversized images can force D3D resources into ordinary host heap blocks.
    // Their Xbox identity-map pointers preserve the host low 28 bits even though
    // those blocks are absent from the contiguous-memory tracker. Accept the
    // alias only when the complete recovered span is committed and writable.
    // The loaded XBE occupies the same low-address space, so never reinterpret
    // its bytes as backing for the synthesized 0x80010000 kernel image.
    const ULONG HostAlias = Address & 0x0FFFFFFF;
    if(!IsGuestImageAddress(HostAlias) && EmuIsWritableHostRange(HostAlias, Size))
    {
        return (BYTE*)(uintptr_t)HostAlias;
    }

    return nullptr;
}

bool EmuReadPhysicalMap(ULONG Address, ULONG Size, ULONG* Value)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Size > sizeof(*Value) || Value == nullptr || End < Address)
    {
        return false;
    }

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != nullptr)
    {
        ULONG Result = 0;
        std::memcpy(&Result, Host, Size);
        *Value = Result;
        return true;
    }

    if(!EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
    {
        return false;
    }

    ULONG Result = 0;
    for(ULONG i = 0; i < Size; i++)
    {
        BYTE* Page = EmuGetPhysicalPage(Address + i, false);
        BYTE ByteValue = 0;
        if(Page != nullptr)
        {
            ByteValue = Page[(Address + i) & (EmuPhysicalPageSize - 1)];
        }

        Result |= (ULONG)ByteValue << (i * 8);
    }

    *Value = Result;
    return true;
}

bool EmuWritePhysicalMap(ULONG Address, ULONG Size, ULONG Value)
{
    // Guest and host both store the low byte first.
    return Size <= sizeof(Value) &&
           EmuWritePhysicalMapBytes(Address, reinterpret_cast<const BYTE*>(&Value), Size);
}

bool EmuNv2aPhysicalPushSpanMapped(ULONG Address, ULONG Size)
{
    if(Size == 0 || Address + Size - 1 < Address ||
       !EmuIsPhysicalMapAddress(Address) ||
       !EmuIsPhysicalMapAddress(Address + Size - 1))
    {
        return false;
    }
    if(EmuPhysicalHostSpan(Address, Size) != nullptr)
    {
        return true;
    }

    const ULONG FirstPage = EmuPhysicalMapPageAddress(Address) & ~(EmuPhysicalPageSize - 1);
    const ULONG LastPage =
        EmuPhysicalMapPageAddress(Address + Size - 1) & ~(EmuPhysicalPageSize - 1);
    for(ULONG Page = FirstPage;; Page += EmuPhysicalPageSize)
    {
        if(EmuGetPhysicalPage(Page, false) == nullptr)
        {
            return false;
        }
        if(Page == LastPage)
        {
            return true;
        }
        if(Page > LastPage - EmuPhysicalPageSize)
        {
            return false;
        }
    }
}

bool EmuWritePhysicalMapBytes(ULONG Address, const BYTE* Data, ULONG Size)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Data == nullptr || End < Address)
    {
        return false;
    }

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != nullptr)
    {
        memcpy(Host, Data, Size);
        return true;
    }

    if(!EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
    {
        return false;
    }

    for(ULONG i = 0; i < Size; i++)
    {
        BYTE* Page = EmuGetPhysicalPage(Address + i, true);
        if(Page == nullptr)
        {
            return false;
        }

        Page[(Address + i) & (EmuPhysicalPageSize - 1)] = Data[i];
    }

    return true;
}

extern "C" bool EmuWritePhysicalMapBytesFromHle(ULONG Address, const BYTE* Data, ULONG Size)
{
    return EmuWritePhysicalMapBytes(Address, Data, Size);
}

static bool ValidRepeatedDestination(ULONG Address, ULONG Count, ULONG Size, bool DirectionDown)
{
    if(Count == 0 || Size == 0)
    {
        return false;
    }

    ULONGLONG TotalSize = (ULONGLONG)Count * Size;
    if(TotalSize > 0x100000000ULL)
    {
        return false;
    }

    ULONG FirstAddress = Address;
    ULONG LastAddress = Address;

    if(DirectionDown)
    {
        ULONGLONG Span = TotalSize - Size;
        if(Span > Address)
        {
            return false;
        }

        FirstAddress = Address - (ULONG)Span;
    }
    else
    {
        ULONGLONG End = (ULONGLONG)Address + TotalSize - 1;
        if(End > 0xFFFFFFFFULL)
        {
            return false;
        }

        LastAddress = (ULONG)End;
    }

    return EmuIsPhysicalMapAddress(FirstAddress) && EmuIsPhysicalMapAddress(LastAddress);
}

bool EmuWritePhysicalMapRepeated(ULONG Address, ULONG Count, ULONG Size, ULONG Value, bool DirectionDown)
{
    if(!ValidRepeatedDestination(Address, Count, Size, DirectionDown))
    {
        return false;
    }

    ULONG CurrentAddress = Address;
    for(ULONG i = 0; i < Count; i++)
    {
        if(!EmuWritePhysicalMap(CurrentAddress, Size, Value))
        {
            return false;
        }

        if(DirectionDown)
        {
            CurrentAddress -= Size;
        }
        else
        {
            CurrentAddress += Size;
        }
    }

    return true;
}

static bool EmuReadMemoryValue(ULONG Address, ULONG Size, ULONG* Value)
{
    if(Value == nullptr)
    {
        return false;
    }

    if(EmuIsPhysicalMapAddress(Address))
    {
        return EmuReadPhysicalMap(Address, Size, Value);
    }

    __try
    {
        if(Size == 1)
        {
            *Value = *(BYTE*)Address;
        }
        else if(Size == 4)
        {
            std::memcpy(Value, reinterpret_cast<const void*>(Address), sizeof(*Value));
        }
        else
        {
            return false;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }

    return true;
}

bool EmuCopyToPhysicalMapRepeated(ULONG DestinationAddress, ULONG SourceAddress, ULONG Count, ULONG Size, bool DirectionDown)
{
    if(!ValidRepeatedDestination(DestinationAddress, Count, Size, DirectionDown))
    {
        return false;
    }

    ULONG CurrentDestination = DestinationAddress;
    ULONG CurrentSource = SourceAddress;
    for(ULONG i = 0; i < Count; i++)
    {
        ULONG Value = 0;
        if(!EmuReadMemoryValue(CurrentSource, Size, &Value))
        {
            return false;
        }

        if(!EmuWritePhysicalMap(CurrentDestination, Size, Value))
        {
            return false;
        }

        if(DirectionDown)
        {
            CurrentDestination -= Size;
            CurrentSource -= Size;
        }
        else
        {
            CurrentDestination += Size;
            CurrentSource += Size;
        }
    }

    return true;
}

// Bulk-read a contiguous span from the physical-map shadow, walking one page at
// a time (byte-at-a-time via EmuReadPhysicalMap would be ~1e9 ops for a 256 KiB
// texture). Unbacked pages read as zero.
bool EmuCopyPhysicalMapBlock(ULONG Address, BYTE* Dst, ULONG Size)
{
    ULONG End = Address + Size - 1;
    if(Size == 0 || Dst == nullptr || End < Address ||
       !EmuIsPhysicalMapAddress(Address) || !EmuIsPhysicalMapAddress(End))
    {
        return false;
    }

    BYTE* Host = EmuPhysicalHostSpan(Address, Size);
    if(Host != nullptr)
    {
        memcpy(Dst, Host, Size);
        return true;
    }

    ULONG Copied = 0;
    while(Copied < Size)
    {
        ULONG Cur = Address + Copied;
        ULONG PageOffset = Cur & (EmuPhysicalPageSize - 1);
        ULONG Chunk = EmuPhysicalPageSize - PageOffset;
        if(Chunk > Size - Copied)
        {
            Chunk = Size - Copied;
        }

        BYTE* Page = EmuGetPhysicalPage(Cur, false);
        if(Page != nullptr)
        {
            memcpy(Dst + Copied, Page + PageOffset, Chunk);
        }
        else
        {
            ZeroMemory(Dst + Copied, Chunk);
        }

        Copied += Chunk;
    }

    return true;
}
