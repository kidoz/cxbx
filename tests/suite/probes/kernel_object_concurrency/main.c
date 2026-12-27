// SPDX-License-Identifier: MIT
// Stress guest object aliases and the self-suspend/resume handoff. Only
// the main thread writes the trace, after each bounded phase has completed.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

enum
{
    cycles = 32,
    iterations = 256,
    workers = 3
};
static HANDLE ready, start, trigger, companion;
enum WaitTest
{
    Single,
    Alertable,
    Any,
    All,
    FullAny,
    FullAll,
    Atomic
};
static enum WaitTest wait_test;
static HANDLE full_set[64];
static PVOID held;
static volatile LONG resumed, finished;

static int wait_for(HANDLE handle)
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -30000000;
    return NtWaitForSingleObject(handle, FALSE, &timeout) == 0;
}

static void NTAPI suspend_self(PKSTART_ROUTINE routine, PVOID context)
{
    for(unsigned i = 0; i < cycles; ++i)
    {
        ULONG previous = 1;
        if(NtSetEvent(ready, NULL) ||
           NtSuspendThread((HANDLE)(intptr_t)-2, &previous) || previous != 0)
            break;
        InterlockedIncrement(&resumed);
    }
    PsTerminateSystemThread(0);
}

static int resume_each(HANDLE thread)
{
    for(unsigned i = 0; i < cycles; ++i)
    {
        if(!wait_for(ready))
            return 0;
        // The signal may arrive just before the worker suspends itself.
        ULONG previous = 0;
        for(unsigned retry = 0; retry < 200 && !previous; ++retry)
        {
            if(NtResumeThread(thread, &previous))
                return 0;
            if(!previous)
                Sleep(1);
        }
        if(previous != 1)
            return 0;
    }
    return wait_for(thread) && resumed == cycles;
}

static int wait_for_signal(void)
{
    LARGE_INTEGER timeout;
    timeout.QuadPart = -30000000;
    if(wait_test == Single || wait_test == Alertable)
    {
        return !NtWaitForSingleObject(trigger, wait_test == Alertable, &timeout);
    }
    if(wait_test == Atomic)
    {
        return !NtSignalAndWaitForSingleObjectEx(ready, trigger, KernelMode, FALSE, &timeout);
    }
    if(wait_test == FullAny || wait_test == FullAll)
    {
        const NTSTATUS result = NtWaitForMultipleObjectsEx(
            64, full_set, wait_test == FullAny ? WaitAny : WaitAll, KernelMode, FALSE, &timeout);
        return result == (wait_test == FullAny ? 63 : 0);
    }
    HANDLE pair[] = { companion, trigger };
    const NTSTATUS result = NtWaitForMultipleObjectsEx(
        2, pair, wait_test == Any ? WaitAny : WaitAll, KernelMode, TRUE, &timeout);
    return result == (wait_test == Any ? 1 : 0);
}

static void NTAPI wait_for_trigger(PKSTART_ROUTINE routine, PVOID context)
{
    if((wait_test == Atomic || !NtSetEvent(ready, NULL)) && wait_for_signal())
    {
        NtSetEvent(ready, NULL);
    }
    PsTerminateSystemThread(0);
}

static int suspend_waiter(enum WaitTest test)
{
    wait_test = test;
    HANDLE waiter = NULL;
    ULONG previous = 0;
    LARGE_INTEGER poll = { 0 };
    if(NtCreateEvent(&companion, NULL, NotificationEvent, test == All) ||
       NtCreateEvent(&trigger, NULL, SynchronizationEvent, FALSE))
    {
        return 0;
    }
    if(test == FullAny || test == FullAll)
    {
        for(unsigned i = 0; i < 63; ++i)
        {
            if(NtCreateEvent(&full_set[i], NULL, NotificationEvent, test == FullAll))
            {
                return 0;
            }
        }
        full_set[63] = trigger;
    }
    if(PsCreateSystemThreadEx(&waiter, 0, 65536, 0, NULL, NULL, NULL, FALSE, FALSE, wait_for_trigger) ||
       !wait_for(ready))
    {
        return 0;
    }
    // Exercise suspension after entry into the native wait.
    if(test != Atomic)
    {
        Sleep(10);
    }
    if(NtSuspendThread(waiter, &previous) || previous != 0 ||
       NtSuspendThread(waiter, &previous) || previous != 1)
    {
        return 0;
    }
    // A suspended waiter must leave the signal for a runnable peer,
    // including after the first of two matching resumes.
    for(ULONG count = 2; count; --count)
    {
        if(NtSetEvent(trigger, NULL) || NtWaitForSingleObject(trigger, FALSE, &poll) ||
           NtResumeThread(waiter, &previous) || previous != count)
        {
            return 0;
        }
    }
    if(test == Atomic)
    {
        Sleep(10);
        if(NtWaitForSingleObject(ready, FALSE, &poll) != 0x102)
        {
            return 0;
        }
    }
    if(NtSetEvent(trigger, NULL) || !wait_for(ready) || !wait_for(waiter))
    {
        return 0;
    }
    if(test == FullAny || test == FullAll)
    {
        for(unsigned i = 0; i < 63; ++i)
        {
            if(NtClose(full_set[i]))
            {
                return 0;
            }
        }
    }
    return !NtClose(waiter) && !NtClose(trigger) && !NtClose(companion);
}

static volatile NTSTATUS nested_status;

static VOID NTAPI poll_in_apc(PVOID first, PVOID second, PVOID third)
{
    LARGE_INTEGER poll = { 0 };
    nested_status = NtWaitForSingleObject(ready, FALSE, &poll);
}

static int alertable_wait(WAIT_TYPE type)
{
    HANDLE current = NULL;
    if(NtDuplicateObject((HANDLE)(intptr_t)-2, &current, 0))
    {
        return 0;
    }
    // The APC enters a nested wait before the outer wait returns. Neither
    // the private event nor its index may leak into the guest result.
    HANDLE pair[] = { current, ready };
    LARGE_INTEGER timeout;
    timeout.QuadPart = -10000000;
    nested_status = 0;
    const int ok = !NtQueueApcThread(current, poll_in_apc, NULL, NULL, NULL) &&
                   NtWaitForMultipleObjectsEx(2, pair, type, KernelMode, TRUE, &timeout) == 0xC0 &&
                   nested_status == 0x102;
    return !NtClose(current) && ok;
}

static int exercise_aliases(void)
{
    LARGE_INTEGER poll = { 0 };
    for(unsigned i = 0; i < iterations; ++i)
    {
        HANDLE first = NULL, copy = NULL, moved = NULL;
        PVOID ref = NULL;
        ObfReferenceObject(held);
        if(ObOpenObjectByPointer(held, &ExEventObjectType, &first) ||
           NtDuplicateObject(first, &copy, 0) || NtClose(first) ||
           NtDuplicateObject(copy, &moved, 1) ||
           ObReferenceObjectByHandle(moved, &ExEventObjectType, &ref) ||
           ref != held || NtWaitForSingleObject(moved, FALSE, &poll) || NtClose(moved))
            return 0;
        ObfDereferenceObject(ref);
        ObfDereferenceObject(held);
    }
    return 1;
}

static void NTAPI share_event(PKSTART_ROUTINE routine, PVOID context)
{
    if(wait_for(start) && exercise_aliases())
        InterlockedIncrement(&finished);
    PsTerminateSystemThread(0);
}

int main(void)
{
    xt_begin("v1", "kernel_object_concurrency");
    PS_STATISTICS before = { sizeof(before) }, after = { sizeof(after) };
    xt_check_u32("initial", 0, PsQueryStatistics(&before));

    HANDLE thread = NULL, alias = NULL;
    xt_check_u32("ready", 0, NtCreateEvent(&ready, NULL, SynchronizationEvent, FALSE));
    xt_check_u32("suspender", 0, PsCreateSystemThreadEx(&thread, 0, 65536, 0, NULL, NULL, NULL, TRUE, FALSE, suspend_self));
    xt_check_u32("transfer", 0, NtDuplicateObject(thread, &alias, 1));
    ULONG previous = 0;
    xt_check_bool("resume.initial", 1, !NtResumeThread(alias, &previous) && previous == 1);
    int ok = resume_each(alias);
    xt_check_bool("resume.cycles", 1, ok);
    if(!ok)
        return xt_end();
    NtClose(alias);
    const char* names[] = { "suspend.waiter", "suspend.alertable", "suspend.any", "suspend.all",
                            "suspend.full_any", "suspend.full_all", "suspend.signal_once" };
    for(enum WaitTest test = Single; test <= Atomic; ++test)
    {
        ok = suspend_waiter(test);
        xt_check_bool(names[test], 1, ok);
        if(!ok)
        {
            return xt_end();
        }
    }
    xt_check_bool("apc.any", 1, alertable_wait(WaitAny));
    xt_check_bool("apc.all", 1, alertable_wait(WaitAll));
    NtClose(ready);

    HANDLE event = NULL, threads[workers] = { 0 };
    xt_check_u32("start", 0, NtCreateEvent(&start, NULL, NotificationEvent, FALSE));
    xt_check_u32("shared", 0, NtCreateEvent(&event, NULL, NotificationEvent, TRUE));
    xt_check_u32("reference", 0, ObReferenceObjectByHandle(event, &ExEventObjectType, &held));
    NtClose(event);
    if(!held)
        return xt_end();

    unsigned created = 0;
    for(; created < workers; ++created)
        if(PsCreateSystemThreadEx(&threads[created], 0, 65536, 0, NULL, NULL, NULL, FALSE, FALSE, share_event))
            break;
    xt_check_u32("workers", workers, created);
    NtSetEvent(start, NULL);
    xt_check_bool("main.aliases", 1, exercise_aliases());
    for(unsigned i = 0; i < created; ++i)
    {
        if(!wait_for(threads[i]))
        {
            xt_check_bool("workers.joined", 1, 0);
            return xt_end();
        }
        NtClose(threads[i]);
    }
    xt_check_u32("workers.finished", workers, finished);
    NtClose(start);
    ObfDereferenceObject(held);

    xt_check_bool("cleanup", 1, PsQueryStatistics(&after) == 0 && after.ThreadCount == before.ThreadCount && after.HandleCount == before.HandleCount);
    return xt_end();
}
