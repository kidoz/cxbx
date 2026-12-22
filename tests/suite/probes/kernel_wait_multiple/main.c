// SPDX-License-Identifier: MIT
// Bounded dispatcher checks. Every syscall uses a zero timeout.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static NTSTATUS poll(PVOID objects[], WAIT_TYPE kind)
{
    LARGE_INTEGER zero = { 0 };
    return KeWaitForMultipleObjects(2, objects, kind, Executive, KernelMode, FALSE, &zero, NULL);
}

int main(void)
{
    xt_begin("v1", "kernel_wait_multiple");
    KEVENT a, b;
    PVOID objects[] = { &a, &b };
    KeInitializeEvent(&a, SynchronizationEvent, FALSE);
    KeInitializeEvent(&b, SynchronizationEvent, TRUE);
    xt_check_u32("any.second", 1, (uint32_t)poll(objects, WaitAny));
    xt_check_u32("any.consumed", 0, (uint32_t)b.Header.SignalState);
    xt_check_u32("any.timeout", 0x102, (uint32_t)poll(objects, WaitAny));
    KeSetEvent(&a, 0, FALSE);
    xt_check_u32("all.timeout", 0x102, (uint32_t)poll(objects, WaitAll));
    xt_check_u32("all.preserved", 1, (uint32_t)a.Header.SignalState);
    KeSetEvent(&b, 0, FALSE);
    xt_check_u32("all.ready", 0, (uint32_t)poll(objects, WaitAll));
    xt_check_u32("all.first", 0, (uint32_t)a.Header.SignalState);
    xt_check_u32("all.second", 0, (uint32_t)b.Header.SignalState);
    return xt_end();
}
