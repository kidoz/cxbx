// SPDX-License-Identifier: MIT
// Compare counts relative to the open trace and startup handles.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static PS_STATISTICS initial;

static void counts(const char* name, ULONG threads, ULONG handles)
{
    PS_STATISTICS current = { sizeof(current) };
    NTSTATUS status = PsQueryStatistics(&current);
    xt_check(name, status == 0 && current.ThreadCount == initial.ThreadCount + threads && current.HandleCount == initial.HandleCount + handles,
             "threads=%lu handles=%lu", current.ThreadCount, current.HandleCount);
}

static void NTAPI finish(PKSTART_ROUTINE start, PVOID context)
{
    PsTerminateSystemThread(0);
}

int main(void)
{
    xt_begin("v1", "kernel_process_statistics");
    initial.Length = sizeof(initial);
    xt_check_bool("initial", 1, PsQueryStatistics(&initial) == 0 && initial.ThreadCount == 1);

    HANDLE event = NULL, copy = NULL, moved = NULL;
    xt_check_u32("event.create", 0, NtCreateEvent(&event, NULL, SynchronizationEvent, FALSE));
    counts("event.open", 0, 1);
    xt_check_u32("event.duplicate", 0, NtDuplicateObject(event, &copy, 0));
    counts("event.copied", 0, 2);
    // DUPLICATE_CLOSE_SOURCE replaces the old handle without changing the total.
    xt_check_u32("event.transfer", 0, NtDuplicateObject(copy, &moved, 1));
    counts("event.moved", 0, 2);
    NtClose(event);
    NtClose(moved);
    counts("event.closed", 0, 0);

    HANDLE file = CreateFile("D:\\stats.tmp", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    xt_check_bool("file.create", 1, file != INVALID_HANDLE_VALUE);
    if(file != INVALID_HANDLE_VALUE)
    {
        counts("file.open", 0, 1);
        CloseHandle(file);
        DeleteFile("D:\\stats.tmp");
        counts("file.closed", 0, 0);
    }

    HANDLE timer = NULL, semaphore = NULL;
    xt_check_u32("timer.create", 0, NtCreateTimer(&timer, NULL, NotificationTimer));
    xt_check_u32("semaphore.create", 0, NtCreateSemaphore(&semaphore, NULL, 0, 1));
    counts("sync.open", 0, 2);
    NtClose(timer);
    NtClose(semaphore);
    counts("sync.closed", 0, 0);

    HANDLE self = NULL;
    xt_check_u32("self.duplicate", 0, NtDuplicateObject((HANDLE)(intptr_t)-2, &self, 0));
    counts("self.open", 0, 1);
    NtClose(self);
    counts("self.closed", 0, 0);

    HANDLE thread = NULL;
    NTSTATUS status = PsCreateSystemThreadEx(&thread, 0, 65536, 0, NULL, NULL, NULL, TRUE, FALSE, finish);
    xt_check_u32("thread.create", 0, status);
    if(status == 0)
    {
        counts("thread.suspended", 1, 1);
        HANDLE alias = NULL;
        xt_check_u32("thread.duplicate", 0, NtDuplicateObject(thread, &alias, 0));
        counts("thread.copied", 1, 2);
        NtClose(thread);
        counts("thread.original_closed", 1, 1);
        xt_check_u32("thread.resume", 0, NtResumeThread(alias, NULL));
        LARGE_INTEGER timeout;
        timeout.QuadPart = -20000000;
        xt_check_u32("thread.join", 0, NtWaitForSingleObject(alias, FALSE, &timeout));
        counts("thread.exited", 0, 1);
        NtClose(alias);
        counts("thread.closed", 0, 0);
    }
    return xt_end();
}
