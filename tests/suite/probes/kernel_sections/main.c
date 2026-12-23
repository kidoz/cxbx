// SPDX-License-Identifier: MIT
#include "xtrace.h"
#include <string.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

// Keep the unload target separate from the probe's own code and CRT.
__attribute__((section(".probe"), used)) static volatile DWORD marker = 0x1234abcd;

static void check_section(PXBE_SECTION_HEADER section)
{
    WORD head = *section->HeadReferenceCount;
    WORD tail = *section->TailReferenceCount;
    DWORD delta = section->HeadReferenceCount == section->TailReferenceCount ? 2 : 1;
    xt_check_u32("xe.preloaded", 1, section->SectionReferenceCount);
    xt_check_u32("xe.original", 0x1234abcd, marker);
    marker = 0xfedcba98;
    xt_check_u32("xe.load", 0, XeLoadSection(section));
    xt_check_u32("xe.load.count", 2, section->SectionReferenceCount);
    xt_check_u32("xe.load.head", head, *section->HeadReferenceCount);
    xt_check_u32("xe.load.tail", tail, *section->TailReferenceCount);
    xt_check_u32("xe.unload", 0, XeUnloadSection(section));
    xt_check_u32("xe.unload.count", 1, section->SectionReferenceCount);
    xt_check_u32("xe.retained", 0xfedcba98, marker);
    xt_check_u32("xe.final", 0, XeUnloadSection(section));
    xt_check_u32("xe.final.count", 0, section->SectionReferenceCount);
    xt_check_u32("xe.final.head", head - delta, *section->HeadReferenceCount);
    xt_check_u32("xe.final.tail", tail - delta, *section->TailReferenceCount);
    xt_check_u32("xe.underflow", 0xc000000d, XeUnloadSection(section));
    xt_check_u32("xe.reload", 0, XeLoadSection(section));
    xt_check_u32("xe.reload.count", 1, section->SectionReferenceCount);
    xt_check_u32("xe.reload.head", head, *section->HeadReferenceCount);
    xt_check_u32("xe.reload.tail", tail, *section->TailReferenceCount);
    xt_check_u32("xe.restored", 0x1234abcd, marker);
}

int main(void)
{
    xt_begin("v1", "kernel_sections");
    const DWORD count = *(volatile DWORD*)0x1011c;
    PXBE_SECTION_HEADER table = *(PXBE_SECTION_HEADER volatile*)0x10120;
    PXBE_SECTION_HEADER probe = NULL;
    for(DWORD i = 0; i < count; ++i)
    {
        if(table[i].VirtualAddress == (DWORD)&marker && table[i].SectionName &&
           strcmp(table[i].SectionName, ".probe") == 0)
        {
            probe = &table[i];
        }
    }
    xt_check_bool("xe.dedicated_section", 1, probe != NULL);
    if(probe)
    {
        check_section(probe);
    }

    volatile DWORD* page = MmAllocateContiguousMemory(4096);
    xt_check_bool("sse.allocated", 1, page != NULL);
    if(page)
    {
        DWORD value = 0x40600000;
        volatile DWORD* alias = (volatile DWORD*)(0x80000000u | (DWORD)MmGetPhysicalAddress((void*)page));
        page[1] = 0xabcdef01;
        __asm__ volatile("movss %1, %%xmm1\n\tmovss %%xmm1, (%0)"
                         : : "r"(alias), "m"(value) : "xmm1", "memory");
        xt_check_u32("sse.movss", value, page[0]);
        xt_check_u32("sse.neighbor", 0xabcdef01, page[1]);
        volatile DWORD* source = alias;
        volatile DWORD* target = alias + 2;
        DWORD count = 3;
        __asm__ volatile("movsl" : "+S"(source), "+D"(target), "+c"(count) : : "memory");
        xt_check_u32("movs.copied", value, page[2]);
        xt_check_u32("movs.source", 1, source - alias);
        xt_check_u32("movs.target", 3, target - alias);
        xt_check_u32("movs.count", 3, count);
        MmFreeContiguousMemory((void*)page);
    }
    return xt_end();
}
