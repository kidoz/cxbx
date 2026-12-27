// SPDX-License-Identifier: MIT
#define _XBOXKRNL_LOCAL_
#define POINTER_64 __ptr64
#include <windows.h>
namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "win32/native_memory.h"
#include "win32/native_call.h"

namespace cxbx::platform
{
long AllocateVirtual(void** base, ULONG zeroBits, ULONG* bytes, ULONG type, ULONG protect)
{
    return NtDll::NtAllocateVirtualMemory(GetCurrentProcess(), base, zeroBits, bytes, type, protect);
}

long FreeVirtual(void** base, ULONG* bytes, ULONG type)
{
    return NtDll::NtFreeVirtualMemory(GetCurrentProcess(), base, bytes, type);
}

bool QueryVirtual(const void* address, MEMORY_BASIC_INFORMATION& region)
{
    return VirtualQuery(address, &region, sizeof(region)) == sizeof(region);
}

void* NativeHeap::Create(ULONG flags, void* base, ULONG reserve, ULONG commit, bool lock)
{
    // HeapCreate cannot express a caller-supplied base or separate reserve
    // and commit sizes for a growable heap.
    NtDll::RTL_HEAP_DEFINITION definition{};
    definition.Length = sizeof(definition);
    return NtDll::RtlCreateHeap(flags, base, reserve, commit, lock, &definition);
}

NativeHeap NativeHeap::Process()
{
    return { GetProcessHeap() };
}

bool NativeHeap::Owns(void* memory) const
{
    return memory && NativeCallOr(false, [&]
                                  { return HeapValidate(handle, 0, memory) != FALSE; });
}

void* NativeHeap::Allocate(ULONG flags, ULONG bytes) const
{
    return HeapAlloc(handle, flags, bytes);
}

void* NativeHeap::Resize(ULONG flags, void* memory, ULONG bytes) const
{
    return HeapReAlloc(handle, flags, memory, bytes);
}

bool NativeHeap::Free(ULONG flags, void* memory) const
{
    return HeapFree(handle, flags, memory);
}

ULONG NativeHeap::Size(ULONG flags, void* memory) const
{
    return HeapSize(handle, flags, memory);
}
} // namespace cxbx::platform
