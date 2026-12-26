// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "kernel_lifecycle.h"
#include <cstdio>

cxbx::kernel::GuestThreadRegistry g_EmuThreads;

void EmuRegisterInitialThread()
{
    const std::lock_guard lock(g_EmuThreads.mutex);
    g_EmuThreads.RegisterLocked(GetCurrentThreadId(), 0);
}

void EmuRetireCurrentThread()
{
    const std::lock_guard lock(g_EmuThreads.mutex);
    g_EmuThreads.RetireLocked(GetCurrentThreadId());
}

static ULONG EmuProbeThreadSuspendCount(HANDLE ThreadHandle)
{
    if(GetThreadId(ThreadHandle) == GetCurrentThreadId())
    {
        return 0;
    }

    DWORD Previous = SuspendThread(ThreadHandle);
    if(Previous == (DWORD)-1)
    {
        return 0;
    }

    if(ResumeThread(ThreadHandle) == (DWORD)-1)
    {
        return 0;
    }
    return Previous;
}

bool EmuIsValidHostThread(HANDLE ThreadHandle)
{
    return ThreadHandle != NULL &&
           ThreadHandle != INVALID_HANDLE_VALUE &&
           GetThreadId(ThreadHandle) != 0;
}

// Opt-in suspend/resume audit (CXBX_SUSPEND_TRACE=1). A title that uses
// self-suspend as a scheduler primitive parks its worker threads and relies on
// a dispatcher to resume them; a single lost resume strands one thread forever
// and the log goes quiet with no fault. One line per transition, plus a
// snapshot of every thread still carrying a logical count, is enough to name
// the thread whose count never returns to zero.
bool EmuSuspendTraceEnabled()
{
    static int Enabled = -1;

    if(Enabled < 0)
    {
        char Buffer[8] = {};
        const ::DWORD Length =
            GetEnvironmentVariableA("CXBX_SUSPEND_TRACE", Buffer, sizeof(Buffer));
        Enabled = (Length > 0 && Buffer[0] == '1') ? 1 : 0;
    }

    return Enabled == 1;
}

// Callers hold g_EmuThreads.mutex.
void EmuTraceSuspendLocked(
    const char* Operation, DWORD TargetThreadId,
    const EmuThreadSuspendState& SuspendState)
{
    if(!EmuSuspendTraceEnabled())
        return;

    printf("SUSP| %-10s target=0x%.04lX by=0x%.04lX logical=%u host=%u selfpending=%d\n",
           Operation, TargetThreadId, GetCurrentThreadId(),
           SuspendState.LogicalCount, SuspendState.HostCount,
           SuspendState.SelfSuspendPending ? 1 : 0);

    ULONG Outstanding = 0;
    for(const auto& Entry : g_EmuThreads.EntriesLocked())
    {
        if(Entry.second.LogicalCount != 0)
        {
            printf("SUSP|   outstanding tid=0x%.04X logical=%u host=%u\n",
                   Entry.first, Entry.second.LogicalCount,
                   Entry.second.HostCount);
            Outstanding++;
        }
    }
    if(Outstanding == 0)
        printf("SUSP|   outstanding none\n");

    fflush(stdout);
}

EmuThreadSuspendState&
EmuThreadSuspendStateForHandleLocked(HANDLE ThreadHandle)
{
    const DWORD ThreadId = GetThreadId(ThreadHandle);
    if(auto* state = g_EmuThreads.FindLocked(ThreadId))
    {
        return *state;
    }
    return g_EmuThreads.ObserveLocked(ThreadId, EmuProbeThreadSuspendCount(ThreadHandle));
}
