// SPDX-License-Identifier: MIT
#include "../../hle/runtime/usb_memory.h"
#define POINTER_64 __ptr64
#include <windows.h>
#include <cstring>

std::uint32_t UsbThreadId()
{
    return GetCurrentThreadId();
}

std::FILE* UsbTraceStream()
{
    return stdout;
}

extern "C" ULONG EmuContiguousHostFromPhysical(ULONG PhysicalAddress);

// Defined in kernel_emulation.cpp: reverse-map a physical address into a
// buffer window the guest pinned with MmLockUnlockBufferPages. This is the
// only way back to a DMA buffer whose virtual address sits above the 128MB
// physical size -- MmGetPhysicalAddress masks those (VA 0x097700C2 reports
// physical 0x017700C2), so identity translation would land in unrelated (or
// unmapped) memory.
extern "C" ULONG EmuLockedBufferHostFromPhysical(ULONG Physical);

// The driver programs the controller with physical addresses. A fake physical
// handed out by MmGetPhysicalAddress reverse-maps to its contiguous host
// block; a masked physical of a locked DMA buffer reverse-maps through the
// lock registry; anything else (guest low-window RAM, an untranslated host
// pointer) is directly addressable in this process and the SEH-guarded
// accessors below validate it. The 0x80000000 kernel window is a cached alias
// of physical memory, so strip it first.
std::uint32_t EmuUsb0HostFromPhysical(std::uint32_t Physical)
{
    ULONG Address = Physical;
    if((Address & 0xF8000000) == 0x80000000)
    {
        Address &= 0x07FFFFFFu;
    }

    if(Address == 0)
    {
        return 0;
    }

    ULONG Host = EmuContiguousHostFromPhysical(Address);
    if(Host != 0)
    {
        return Host;
    }

    Host = EmuLockedBufferHostFromPhysical(Address);
    if(Host != 0)
    {
        return Host;
    }

    return Address;
}

bool EmuUsb0ReadGuest(std::uint32_t Physical, void* Dst, std::uint32_t Size)
{
    ULONG Host = EmuUsb0HostFromPhysical(Physical);
    if(Host == 0 || Dst == NULL || Size == 0)
    {
        return false;
    }

    __try
    {
        memcpy(Dst, (const void*)Host, Size);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool EmuUsb0WriteGuest(std::uint32_t Physical, const void* Src, std::uint32_t Size)
{
    ULONG Host = EmuUsb0HostFromPhysical(Physical);
    if(Host == 0 || Src == NULL || Size == 0)
    {
        return false;
    }

    __try
    {
        memcpy((void*)Host, Src, Size);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
