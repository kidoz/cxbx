// SPDX-License-Identifier: MIT
// Bounded dispatcher checks with polling, relative and absolute timeouts.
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

    KSEMAPHORE sem;
    KeInitializeSemaphore(&sem, 0, 3);
    PVOID mixed[] = { &a, &sem };
    xt_check_u32("ke.sem.previous", 0, KeReleaseSemaphore(&sem, 0, 2, FALSE));
    xt_check_u32("ke.mixed.timeout", 0x102, poll(mixed, WaitAll));
    xt_check_u32("ke.sem.preserved", 2, sem.Header.SignalState);
    KeSetEvent(&a, 0, FALSE);
    xt_check_u32("ke.mixed.all", 0, poll(mixed, WaitAll));
    xt_check_u32("ke.mixed.any", 1, poll(mixed, WaitAny));
    xt_check_u32("ke.sem.empty", 0, sem.Header.SignalState);

    // XAPI audio worker shutdown waits on an array of handles via ordinal 235.
    HANDLE events[2] = { NULL, NULL };
    LARGE_INTEGER zero = { 0 };
    xt_check_u32("nt.first", 0, NtCreateEvent(&events[0], NULL, SynchronizationEvent, FALSE));
    xt_check_u32("nt.second", 0, NtCreateEvent(&events[1], NULL, SynchronizationEvent, TRUE));
    if(events[0] && events[1])
    {
        xt_check_u32("nt.signal_and_wait", 0, NtSignalAndWaitForSingleObjectEx(events[0], events[1], KernelMode, TRUE, &zero));
        xt_check_u32("nt.signal_consumed", 0, NtWaitForSingleObject(events[0], FALSE, &zero));
        // The second event has been consumed. The first must still be signaled
        // on timeout. A positive value of one is an expired absolute deadline.
        LARGE_INTEGER relative = { 0 }, past = { 0 };
        relative.QuadPart = -100000;
        past.QuadPart = 1;
        xt_check_u32("nt.signal_poll", 0x102, NtSignalAndWaitForSingleObjectEx(events[0], events[1], UserMode, FALSE, &zero));
        xt_check_u32("nt.signal_preserved", 0, NtWaitForSingleObject(events[0], FALSE, &zero));
        xt_check_u32("nt.signal_relative", 0x102, NtSignalAndWaitForSingleObjectEx(events[0], events[1], UserMode, TRUE, &relative));
        xt_check_u32("nt.signal_absolute", 0x102, NtSignalAndWaitForSingleObjectEx(events[0], events[1], UserMode, FALSE, &past));
        xt_check_u32("nt.signal_after_timeout", 0, NtWaitForSingleObject(events[0], FALSE, &zero));
        NtSetEvent(events[1], NULL);
        xt_check_u32("nt.all.timeout", 0x102, NtWaitForMultipleObjectsEx(
            2, events, WaitAll, KernelMode, FALSE, &zero));
        xt_check_u32("nt.any.second", 1, NtWaitForMultipleObjectsEx(
            2, events, WaitAny, KernelMode, FALSE, &zero));
        xt_check_u32("nt.any.timeout", 0x102, NtWaitForMultipleObjectsEx(
            2, events, WaitAny, KernelMode, FALSE, &zero));
        NtSetEvent(events[0], NULL);
        NtSetEvent(events[1], NULL);
        xt_check_u32("nt.all.ready", 0, NtWaitForMultipleObjectsEx(
            2, events, WaitAll, KernelMode, FALSE, &zero));
        HANDLE semaphore = NULL, moved = NULL;
        LONG previous = -1;
        xt_check_u32("nt.sem.create", 0, NtCreateSemaphore(&semaphore, NULL, 0, 2));
        xt_check_u32("nt.sem.move", 0, NtDuplicateObject(semaphore, &moved, 1));
        xt_check_u32("nt.sem.release", 0, NtReleaseSemaphore(moved, 1, &previous));
        xt_check_u32("nt.sem.previous", 0, previous);
        HANDLE pair[] = { events[0], moved };
        xt_check_u32("nt.mixed.any", 1, NtWaitForMultipleObjectsEx(2, pair, WaitAny, KernelMode, FALSE, &zero));
        xt_check_u32("nt.sem.stale", 0xC0000008, NtReleaseSemaphore(semaphore, 1, NULL));
        NtClose(moved);
        xt_check_u32("nt.closed.multiple", 0xC0000008, NtWaitForMultipleObjectsEx(2, pair, WaitAny, KernelMode, FALSE, &zero));
        xt_check_u32("nt.closed.signal_wait", 0xC0000008, NtSignalAndWaitForSingleObjectEx(events[0], moved, KernelMode, FALSE, &zero));
        xt_check_u32("nt.closed.no_signal", 0x102, NtWaitForSingleObject(events[0], FALSE, &zero));
        NtClose(events[0]);
        NtClose(events[1]);
    }
    return xt_end();
}
