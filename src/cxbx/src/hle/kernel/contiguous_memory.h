#ifndef CXBX_CONTIGUOUS_MEMORY_H
#define CXBX_CONTIGUOUS_MEMORY_H

#include <windows.h>

inline constexpr ULONG EmuXboxPhysicalMemoryBytes = 64 * 1024 * 1024;

// Call in host FS context. The caller supplies the page-rounded allocation size.
void* EmuAllocateContiguous(ULONG size, ULONG alignment, ULONG lowest = 0, ULONG highest = 0xFFFFFFFFu);
bool EmuSharedXboxRam(ULONG address);
bool EmuFreeContiguous(void* address);
ULONG EmuQueryContiguousMemoryPhysicalAddress(void* address);
ULONG EmuQueryContiguousMemoryAllocationSize(void* address);
ULONG EmuCommittedContiguousMemoryBytes();

extern "C" PVOID EmuAllocateContiguousMemoryHost(ULONG bytes, ULONG alignment);
extern "C" ULONG EmuContiguousBlockBase(ULONG hostAddress, ULONG* blockSize);
extern "C" ULONG EmuContiguousHostFromPhysical(ULONG physicalAddress);

#endif // CXBX_CONTIGUOUS_MEMORY_H
