#ifndef CXBX_MEMORY_PROTECTION_H
#define CXBX_MEMORY_PROTECTION_H

#include "page_reservation.h"
#include <windows.h>

inline constexpr ULONG EmuPageSize = cxbx::kernel::page::Size;

constexpr ULONG EmuSystemMemoryPages(ULONG bytes)
{
    return (bytes + EmuPageSize - 1) / EmuPageSize;
}

constexpr ULONG EmuRoundToPageSize(ULONG bytes)
{
    return EmuSystemMemoryPages(bytes) * EmuPageSize;
}

void* EmuMapIoSpace(ULONG physicalAddress, ULONG bytes, ULONG protection, bool& ownsAllocation);
bool EmuUnmapIoSpace(void* address);
bool EmuQueryIoSpace(void* address, MEMORY_BASIC_INFORMATION& info);
NTSTATUS EmuProtectVirtualMemory(void* address, ULONG bytes, ULONG protection, ULONG* previous);
ULONG EmuQueryAddressProtect(void* address);

#endif // CXBX_MEMORY_PROTECTION_H
