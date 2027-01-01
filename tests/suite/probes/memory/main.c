// SPDX-License-Identifier: MIT
// Exercises contiguous RAM and the separate system-memory reservation.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static void system_memory(void)
{
    const SIZE_T page = 4096;
    MM_STATISTICS before = { sizeof(before) }, during = { sizeof(during) }, after = { sizeof(after) };
    xt_check_u32("system.stats", 0, MmQueryStatistics(&before));
    unsigned char* block = MmAllocateSystemMemory(page + 1, PAGE_READWRITE);
    xt_check_bool("system.alloc", 1, block != NULL);
    if(!block)
        return;

    xt_check_bool("system.valid", 1, MmIsAddressValid(block));
    xt_check_u32("system.size", page * 2, MmQueryAllocationSize(block));
    xt_check_u32("system.interior", page, MmQueryAllocationSize(block + page));
    xt_check_bool("system.committed", 1, MmQueryStatistics(&during) == 0 && during.VirtualMemoryBytesCommitted == before.VirtualMemoryBytesCommitted + page * 2);
    block[0] = 37;
    block[page] = 41;
    MmSetAddressProtect(block + page, page, PAGE_READONLY);
    xt_check_u32("system.first.rw", PAGE_READWRITE, MmQueryAddressProtect(block));
    xt_check_u32("system.second.ro", PAGE_READONLY, MmQueryAddressProtect(block + page));
    PVOID address = block + page;
    SIZE_T size = page;
    ULONG old = 0;
    xt_check_u32("system.protect", 0, NtProtectVirtualMemory(&address, &size, PAGE_READWRITE, &old));
    xt_check_u32("system.previous", PAGE_READONLY, old);
    xt_check_u32("system.readback", 78, block[0] + block[page]);
    xt_check_u32("system.freed", 2, MmFreeSystemMemory(block, 0));
    xt_check_bool("system.invalid", 0, MmIsAddressValid(block));
    xt_check_u32("system.retired", 0, MmQueryAllocationSize(block));
    MEMORY_BASIC_INFORMATION memory = { 0 };
    xt_check_u32("system.query", 0, NtQueryVirtualMemory(block, &memory));
    xt_check_u32("system.decommitted", MEM_RESERVE, memory.State);
    xt_check_bool("system.reclaimed", 1, MmQueryStatistics(&after) == 0 && after.VirtualMemoryBytesCommitted == before.VirtualMemoryBytesCommitted);
}

static void kernel_stack(void)
{
    const SIZE_T page = 4096;
    unsigned char* top = MmCreateKernelStack(page + 1, FALSE);
    xt_check_bool("stack.alloc", 1, top != NULL);
    if(!top)
        return;

    unsigned char* limit = top - 2 * page;
    const SIZE_T host_extra = 64u * 1024u;
    xt_check_u32("stack.guard", PAGE_NOACCESS, MmQueryAddressProtect(limit - page - host_extra));
    xt_check_u32("stack.usable", PAGE_READWRITE, MmQueryAddressProtect(limit));
    limit[0] = 11;
    top[-1] = 13;
    xt_check_u32("stack.readback", 24, limit[0] + top[-1]);
    MmDeleteKernelStack(top, limit);
}

int main(void)
{
    const SIZE_T SZ = 64u * 1024u; // 64 KiB
    SIZE_T i;

    xt_begin("v1", "memory");

    void* p = MmAllocateContiguousMemory(SZ);
    xt_ev("MmAllocateContiguousMemory(%lu) -> 0x%08lX",
          (unsigned long)SZ, (unsigned long)(uintptr_t)p);
    xt_check_bool("mm.alloc_nonnull", 1, p != NULL);

    if(p != NULL)
    {
        // Contiguous memory must be page-aligned (4 KiB).
        xt_check_u32("mm.alloc_page_aligned", 0u, (uint32_t)((uintptr_t)p & 0xFFFu));

        // Byte pattern write + readback across the whole block.
        unsigned char* b = (unsigned char*)p;
        for(i = 0; i < SZ; i++)
        {
            b[i] = (unsigned char)((i * 31u + 7u) & 0xFFu);
        }
        int ok = 1;
        for(i = 0; i < SZ; i++)
        {
            if(b[i] != (unsigned char)((i * 31u + 7u) & 0xFFu))
            {
                ok = 0;
                break;
            }
        }
        xt_check_bool("mm.readback_pattern", 1, ok);

        // 32-bit word integrity at both ends of the allocation.
        volatile uint32_t* w = (volatile uint32_t*)p;
        w[0] = 0xDEADBEEFu;
        w[(SZ / 4) - 1] = 0xCAFEBABEu;
        xt_check_u32("mm.word_first", 0xDEADBEEFu, w[0]);
        xt_check_u32("mm.word_last", 0xCAFEBABEu, w[(SZ / 4) - 1]);

        MmFreeContiguousMemory(p);
        xt_note("freed contiguous block");
    }

    system_memory();
    kernel_stack();
    return xt_end();
}
