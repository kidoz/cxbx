// SPDX-License-Identifier: GPL-2.0-or-later
#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}

#include "fs_emulation.h"
#include "core/trace.h"
#include "win32/native_status.h"
#include <cstdio>

#include "memory_protection.h"
#include "guest_virtual_range.h"
#include "win32/native_memory.h"

// ******************************************************************
// * 0x00CC - NtProtectVirtualMemory
// ******************************************************************
extern "C" NTSTATUS NTAPI EmuNtProtectVirtualMemory(
    IN OUT PVOID* BaseAddress,
    IN OUT PULONG RegionSize,
    IN ULONG NewProtect,
    OUT PULONG OldProtect)
{
    EmuSwapFS(); // Win2k/XP FS

    NTSTATUS ret = static_cast<NTSTATUS>(0xc000000du);

    if(BaseAddress && *BaseAddress && RegionSize && OldProtect)
    {
        const auto range = cxbx::kernel::CoverGuestPages(reinterpret_cast<ULONG>(*BaseAddress), *RegionSize);
        if(range.size)
        {
            ret = EmuProtectVirtualMemory(*BaseAddress, *RegionSize, NewProtect, OldProtect);
            if(ret == STATUS_SUCCESS)
            {
                *BaseAddress = reinterpret_cast<void*>(range.base);
                *RegionSize = range.size;
            }
        }
    }

    printf("EmuKrnl (0x%X): NtProtectVirtualMemory base=%p size=0x%.08lX new=0x%.08lX old=0x%.08lX ret=0x%.08lX.\n",
           cxbx::trace::HostThreadId(),
           (BaseAddress != NULL) ? *BaseAddress : NULL,
           (ULONG)((RegionSize != NULL) ? *RegionSize : 0),
           NewProtect,
           (ULONG)((OldProtect != NULL) ? *OldProtect : 0),
           ret);

    EmuSwapFS(); // Xbox FS

    return ret;
}

// ******************************************************************
// * 0x00D9 - NtQueryVirtualMemory
// ******************************************************************
extern "C" NTSTATUS NTAPI EmuNtQueryVirtualMemory(
    IN PVOID BaseAddress,
    OUT MEMORY_BASIC_INFORMATION* Buffer)
{
    EmuSwapFS(); // Win2k/XP FS

    NTSTATUS ret = static_cast<NTSTATUS>(0xc000000du);

    if(Buffer != NULL)
    {
        ZeroMemory(Buffer, sizeof(*Buffer));

        ret = EmuQueryIoSpace(BaseAddress, *Buffer) || cxbx::platform::QueryVirtual(BaseAddress, *Buffer)
                  ? NTSTATUS{ 0 }
                  : static_cast<NTSTATUS>(STATUS_UNSUCCESSFUL);
    }

    printf("EmuKrnl (0x%X): NtQueryVirtualMemory base=%p buffer=%p ret=0x%.08lX.\n",
           cxbx::trace::HostThreadId(), BaseAddress, Buffer, ret);

    EmuSwapFS(); // Xbox FS

    return ret;
}
