// SPDX-License-Identifier: MIT
#pragma once

struct _MEMORY_BASIC_INFORMATION;

namespace cxbx::platform
{
// The guest virtual memory API returns native status codes and updates both
// arguments with the actual address and region size selected by the kernel.
long AllocateVirtual(void** base, unsigned long zeroBits, unsigned long* bytes, unsigned long type, unsigned long protect);
long FreeVirtual(void** base, unsigned long* bytes, unsigned long type);
bool QueryVirtual(const void* address, _MEMORY_BASIC_INFORMATION& region);

struct NativeHeap
{
    void* handle;
    static void* Create(unsigned long flags, void* base, unsigned long reserve, unsigned long commit, bool lock);
    static NativeHeap Process();
    bool Owns(void* memory) const;
    void* Allocate(unsigned long flags, unsigned long bytes) const;
    void* Resize(unsigned long flags, void* memory, unsigned long bytes) const;
    bool Free(unsigned long flags, void* memory) const;
    unsigned long Size(unsigned long flags, void* memory) const;
};
} // namespace cxbx::platform
