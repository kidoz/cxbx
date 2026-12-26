// SPDX-License-Identifier: MIT
// A handle reference and the current KTHREAD share one base increment.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

int main(void)
{
    xt_begin("v1", "kernel_thread_priority");
    PKTHREAD current = KeGetCurrentThread();
    HANDLE handle = NULL;
    NTSTATUS status = NtDuplicateObject((HANDLE)(intptr_t)-2, &handle, 0);
    xt_check_u32("duplicate.status", 0, (uint32_t)status);
    if(status == 0)
    {
        PVOID thread = NULL;
        status = ObReferenceObjectByHandle(handle, &PsThreadObjectType, &thread);
        xt_check_u32("reference.status", 0, (uint32_t)status);
        if(status == 0)
        {
            LONG initial = KeQueryBasePriorityThread(current);
            xt_check_bool("set.previous", 1, KeSetBasePriorityThread(thread, 2) == initial);
            xt_check_bool("current.raised", 1, KeQueryBasePriorityThread(current) == 2);
            xt_check_bool("lower.previous", 1, KeSetBasePriorityThread(current, -2) == 2);
            xt_check_bool("alias.lowered", 1, KeQueryBasePriorityThread(thread) == -2);
            xt_check_bool("saturate.previous", 1, KeSetBasePriorityThread(thread, 16) == -2);
            xt_check_bool("current.saturated", 1, KeQueryBasePriorityThread(current) == 16);
            xt_check_bool("restore.previous", 1, KeSetBasePriorityThread(current, initial) == 16);
            xt_check_bool("alias.restored", 1, KeQueryBasePriorityThread(thread) == initial);
            ObfDereferenceObject(thread);
        }
        NtClose(handle);
    }
    return xt_end();
}
