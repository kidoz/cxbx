// SPDX-License-Identifier: MIT
//
// Exercise clock, IDE queue, debugger notification, string and interrupt contracts.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

static BOOLEAN NTAPI interrupt_service(PKINTERRUPT interrupt, PVOID context)
{
    (void)interrupt;
    (void)context;
    return FALSE;
}

int main(void)
{
    xt_begin("v1", "kernel_cov");
    xt_note("v1: self-checks of known-implemented kernel exports");

    // --- KeQuerySystemTime: nonzero and monotonic non-decreasing -------------
    LARGE_INTEGER t1, t2;
    volatile int spin;
    KeQuerySystemTime(&t1);
    for(spin = 0; spin < 200000; spin++)
    {
    }
    KeQuerySystemTime(&t2);
    xt_ev("systime t1=0x%016llX t2=0x%016llX",
          (unsigned long long)t1.QuadPart, (unsigned long long)t2.QuadPart);
    xt_check_bool("ke.systime_nonzero", 1, t1.QuadPart != 0);
    xt_check_bool("ke.systime_monotonic", 1, t2.QuadPart >= t1.QuadPart);

    // --- KeTickCount: readable variable, non-decreasing ----------------------
    DWORD k1 = KeTickCount;
    for(spin = 0; spin < 200000; spin++)
    {
    }
    DWORD k2 = KeTickCount;
    xt_ev("tickcount k1=%lu k2=%lu", (unsigned long)k1, (unsigned long)k2);
    xt_check_bool("ke.tickcount_monotonic", 1, k2 >= k1);

    // Ordinal 357 is inline data. An idle channel still has a circular list.
    const KDEVICE_QUEUE* queue = &IdexChannelObject.DeviceQueue;
    const LIST_ENTRY* head = &queue->DeviceListHead;
    xt_check_u32("idex.queue_type", 0x14, queue->Type);
    xt_check_u32("idex.queue_size", 12, queue->Size);
    xt_check_bool("idex.queue_forward", 1, head->Flink == head);
    xt_check_bool("idex.queue_backward", 1, head->Blink == head);

    // --- RtlEqualString ------------------------------------------------------
    // Build ANSI_STRINGs by hand to avoid depending on RtlInitAnsiString.
    ANSI_STRING a, b, c;
    a.Length = 5;
    a.MaximumLength = 6;
    a.Buffer = (PCHAR) "hello";
    b.Length = 5;
    b.MaximumLength = 6;
    b.Buffer = (PCHAR) "hello";
    c.Length = 5;
    c.MaximumLength = 6;
    c.Buffer = (PCHAR) "world";

    // Both debugger notifications are void stdcall exports. The subsequent
    // string checks also exercise the caller after both stack cleanups.
    DbgLoadImageSymbols(&a, (void*)0x10000, 1);
    DbgUnLoadImageSymbols(&a, (void*)0x10000, 1);
    xt_check_bool("dbg.symbols_returned", 1, a.Length == 5 && a.Buffer[0] == 'h');
    xt_check_bool("rtl.equalstring_eq", 1, RtlEqualString(&a, &b, FALSE));
    xt_check_bool("rtl.equalstring_ne", 0, RtlEqualString(&a, &c, FALSE));

    // --- RtlCompareMemory: returns count of equal leading bytes --------------
    char m1[16], m2[16];
    memcpy(m1, "ABCDEFGHIJKLMNOP", 16);
    memcpy(m2, "ABCDEFGHIJKLMNOP", 16);
    xt_check_u32("rtl.comparemem_equal", 16u, (uint32_t)RtlCompareMemory(m1, m2, 16));
    m2[8] = 'x';
    xt_check_u32("rtl.comparemem_first8", 8u, (uint32_t)RtlCompareMemory(m1, m2, 16));

    // A caller may place live data immediately after the interrupt object.
    // Initialize without connecting it so no device interrupt can fire.
    struct
    {
        KINTERRUPT interrupt;
        volatile uint32_t guard;
    } storage;
    memset(&storage, 0xA5, sizeof(storage));
    storage.guard = 0x12345678u;
    KeInitializeInterrupt(&storage.interrupt, interrupt_service, NULL, 0x31, 1, Latched, FALSE);
    xt_check_u32("ke.interrupt_mode", 1, storage.interrupt.Mode);
    xt_check_u32("ke.interrupt_count", 0, storage.interrupt.ServiceCount);
    xt_check_u32("ke.interrupt_guard", 0x12345678u, storage.guard);

    return xt_end();
}
