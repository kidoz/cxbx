// SPDX-License-Identifier: MIT
// A real thread handle forces allocation of an object header. The current
// thread pseudo-handle takes a different path and should still resolve after it.
#include "xtest.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static volatile unsigned deliveries;
static volatile int arguments_ok;

static VOID NTAPI on_apc(PVOID first, PVOID second, PVOID third)
{
    arguments_ok = (uintptr_t)first == 11 && (uintptr_t)second == 22 && (uintptr_t)third == 33;
    ++deliveries;
}

static unsigned current_pcr(void)
{
    unsigned pcr;
    __asm__ volatile("movl %%fs:0x1c, %0" : "=r"(pcr));
    return pcr;
}

// Ordinary thread APCs may nest at an alertable wait. Both callbacks
// and the interrupted guest must see the same guest PCR.
static volatile unsigned nested_calls, nested, expected_pcr, wrong_fs;
static VOID NTAPI nested_apc(PVOID thread, PVOID second, PVOID third)
{
    wrong_fs |= current_pcr() != expected_pcr;
    if(++nested_calls == 1)
    {
        LARGE_INTEGER delay;
        delay.QuadPart = -100000;
        NtQueueApcThread(thread, nested_apc, thread, NULL, NULL);
        KeDelayExecutionThread(UserMode, TRUE, &delay);
        nested = nested_calls == 2;
        wrong_fs |= current_pcr() != expected_pcr;
    }
}

int main(void)
{
    xt_begin("v1", "kernel_thread_reference");
    PKTHREAD current = KeGetCurrentThread();
    HANDLE pseudo = (HANDLE)(intptr_t)-2;
    HANDLE handle = NULL;
    NTSTATUS status = NtDuplicateObject(pseudo, &handle, 0);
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
        status = NtQueueApcThread(handle, on_apc, (PVOID)11, (PVOID)22, (PVOID)33);
        xt_check_u32("apc.queue", 0, (uint32_t)status);
        LARGE_INTEGER delay;
        delay.QuadPart = -10000;
        KeDelayExecutionThread(UserMode, FALSE, &delay);
        xt_check_u32("apc.deferred", 0, deliveries);
        delay.QuadPart = -500000;
        status = KeDelayExecutionThread(UserMode, TRUE, &delay);
        xt_check_u32("apc.woke", 0xC0, (uint32_t)status);
        xt_check_u32("apc.delivered", 1, deliveries);
        xt_check_bool("apc.arguments", 1, arguments_ok);
        expected_pcr = current_pcr();
        NtQueueApcThread(handle, nested_apc, handle, NULL, NULL);
        delay.QuadPart = -1000000;
        KeDelayExecutionThread(UserMode, TRUE, &delay);
        xt_check_bool("apc.nested", 1, nested && nested_calls == 2);
        xt_check_bool("apc.guest_fs", 1, expected_pcr && !wrong_fs && current_pcr() == expected_pcr);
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
