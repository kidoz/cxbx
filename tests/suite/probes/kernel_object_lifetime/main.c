// SPDX-License-Identifier: MIT
// A pointer reference must outlive the handle used to acquire it.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static void thread_reference(void)
{
    HANDLE source = NULL, reopened = NULL;
    PVOID object = NULL;
    xt_check_u32("thread.duplicate", 0, NtDuplicateObject((HANDLE)(intptr_t)-2, &source, 0));
    xt_check_u32("thread.reference", 0, ObReferenceObjectByHandle(source, &PsThreadObjectType, &object));
    NtClose(source);
    if(!object)
        return;

    PKTHREAD self = KeGetCurrentThread();
    LONG previous = KeSetBasePriorityThread(self, 2);
    xt_check_bool("thread.retained", 1, KeQueryBasePriorityThread(object) == 2);
    KeSetBasePriorityThread(self, previous);
    xt_check_u32("thread.reopen", 0, ObOpenObjectByPointer(object, &PsThreadObjectType, &reopened));
    ObfDereferenceObject(object);
    if(reopened && reopened != INVALID_HANDLE_VALUE)
    {
        PVOID again = NULL;
        xt_check_u32("thread.again", 0, ObReferenceObjectByHandle(reopened, &PsThreadObjectType, &again));
        xt_check_bool("thread.identity", 1, again == object);
        NtClose(reopened);
        if(again)
            ObfDereferenceObject(again);
    }
}

static void event_reference(void)
{
    HANDLE event = NULL, reopened = NULL;
    PVOID object = NULL;
    xt_check_u32("event.create", 0, NtCreateEvent(&event, NULL, NotificationEvent, TRUE));
    xt_check_u32("event.mismatch", 0xC0000024, ObReferenceObjectByHandle(event, &PsThreadObjectType, &object));
    if(object)
        ObfDereferenceObject(object);
    xt_check_u32("event.reference", 0, ObReferenceObjectByHandle(event, &ExEventObjectType, &object));
    NtClose(event);
    if(!object)
        return;

    ObfReferenceObject(object);
    ObfDereferenceObject(object);
    xt_check_u32("event.reopen", 0, ObOpenObjectByPointer(object, &ExEventObjectType, &reopened));
    ObfDereferenceObject(object);
    LARGE_INTEGER poll = { 0 };
    xt_check_u32("event.signaled", 0, NtWaitForSingleObject(reopened, FALSE, &poll));
    NtClose(reopened);
}

static void mutant_lifetime(void)
{
    HANDLE mutant = NULL;
    LARGE_INTEGER poll = { 0 };
    xt_check_u32("mutant.create", 0, NtCreateMutant(&mutant, NULL, FALSE));
    xt_check_u32("mutant.wait", 0, NtWaitForSingleObject(mutant, FALSE, &poll));
    xt_check_u32("mutant.release", 0, NtReleaseMutant(mutant, NULL));
    xt_check_u32("mutant.close", 0, NtClose(mutant));
    // The host may recycle this number during guest shutdown.
    xt_check_u32("mutant.closed_wait", 0xC0000008, NtWaitForSingleObject(mutant, FALSE, &poll));
    xt_check_u32("mutant.closed_release", 0xC0000008, NtReleaseMutant(mutant, NULL));
}

static void directory_aliases(void)
{
    char path[] = "\\ObjectLifetime";
    OBJECT_STRING name = { sizeof(path) - 1, sizeof(path), path };
    OBJECT_ATTRIBUTES attributes = { NULL, &name, 0 };
    HANDLE first = NULL, alias = NULL, moved = NULL, collision = NULL;
    PVOID object = NULL;
    xt_check_u32("directory.create", 0, NtCreateDirectoryObject(&first, &attributes));
    xt_check_u32("directory.collision", 0xC0000035, NtCreateDirectoryObject(&collision, &attributes));
    xt_check_u32("directory.duplicate", 0, NtDuplicateObject(first, &alias, 0));
    NtClose(first);
    xt_check_u32("directory.transfer", 0, NtDuplicateObject(alias, &moved, 1));
    xt_check_u32("directory.lookup", 0, ObReferenceObjectByName(&name, 0, &ObDirectoryObjectType, NULL, &object));
    NtClose(moved);
    if(object)
        ObfDereferenceObject(object);
    xt_check_u32("directory.retired", 0xC0000034, ObReferenceObjectByName(&name, 0, &ObDirectoryObjectType, NULL, &object));
    if(object)
        ObfDereferenceObject(object);
}

int main(void)
{
    xt_begin("v1", "kernel_object_lifetime");
    PS_STATISTICS before = { sizeof(before) }, after = { sizeof(after) };
    xt_check_u32("initial", 0, PsQueryStatistics(&before));
    thread_reference();
    event_reference();
    mutant_lifetime();
    directory_aliases();
    xt_check_bool("closed", 1, PsQueryStatistics(&after) == 0 && after.HandleCount == before.HandleCount);
    return xt_end();
}
