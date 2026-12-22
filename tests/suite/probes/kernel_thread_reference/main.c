// SPDX-License-Identifier: MIT
// A real thread handle forces allocation of an object header. The current
// thread pseudo-handle takes a different path and should still resolve after it.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

int main(void)
{
    xt_begin("v1", "kernel_thread_reference");
    PKTHREAD current = KeGetCurrentThread();
    HANDLE pseudo = (HANDLE)(intptr_t)-2;
    HANDLE handle = NULL;
    NTSTATUS status = NtDuplicateObject(pseudo, &handle, 2); // DUPLICATE_SAME_ACCESS
    xt_check_u32("duplicate.status", 0, (uint32_t)status);
    xt_check_bool("duplicate.real", 1, handle != NULL && handle != pseudo);
    if(status == 0 && handle != NULL && handle != pseudo)
    {
        PVOID thread = NULL;
        status = ObReferenceObjectByHandle(handle, &PsThreadObjectType, &thread);
        xt_check_u32("reference.status", 0, (uint32_t)status);
        xt_check_bool("reference.object", 1, thread != NULL);
        if(status == 0 && thread != NULL)
        {
            ObfDereferenceObject(thread);
        }
        xt_check_u32("duplicate.close", 0, (uint32_t)NtClose(handle));
    }
    PVOID self = NULL;
    status = ObReferenceObjectByHandle(pseudo, &PsThreadObjectType, &self);
    xt_check_u32("self.status", 0, (uint32_t)status);
    xt_check_bool("self.identity", 1, current != NULL && self == current);
    if(status == 0 && self != NULL)
    {
        ObfDereferenceObject(self);
    }
    xt_check_bool("self.restored", 1, KeGetCurrentThread() == current);
    return xt_end();
}
