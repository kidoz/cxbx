// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "win32/native_thread.h"
#include "kernel_lifecycle.h"
#include <cstdio>
#include <cstdlib>

cxbx::kernel::GuestThreadRegistry g_EmuThreads;

void EmuRegisterInitialThread()
{
    const std::lock_guard lock(g_EmuThreads.mutex);
    g_EmuThreads.RegisterLocked(cxbx::platform::NativeThread::CurrentId(), 0);
}

void EmuRetireCurrentThread()
{
    const std::lock_guard lock(g_EmuThreads.mutex);
    g_EmuThreads.RetireLocked(cxbx::platform::NativeThread::CurrentId());
}

bool EmuIsValidHostThread(HANDLE ThreadHandle)
{
    return cxbx::platform::NativeThread{ ThreadHandle }.Id() != 0;
}

// Opt-in suspend/resume audit (CXBX_SUSPEND_TRACE=1). A title that uses
// self-suspend as a scheduler primitive parks its worker threads and relies on
// a dispatcher to resume them; a single lost resume strands one thread forever
// and the log goes quiet with no fault. One line per transition, plus a
// snapshot of every thread still carrying a logical count, is enough to name
// the thread whose count never returns to zero.
bool EmuSuspendTraceEnabled()
{
    static const bool enabled = []
    {
        char value[32]{};
        std::size_t length = 0;
        return getenv_s(&length, value, sizeof(value), "CXBX_SUSPEND_TRACE") == 0 && value[0] == '1';
    }();
    return enabled;
}

// Callers hold g_EmuThreads.mutex.
void EmuTraceSuspendLocked(
    const char* Operation, DWORD TargetThreadId,
    const EmuThreadSuspendState& SuspendState)
{
    if(!EmuSuspendTraceEnabled())
        return;

    printf("SUSP| %-10s target=0x%.04lX by=0x%.04lX logical=%u host=%u selfpending=%d\n",
           Operation, TargetThreadId, cxbx::platform::NativeThread::CurrentId(),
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
    const DWORD ThreadId = cxbx::platform::NativeThread{ ThreadHandle }.Id();
    if(auto* state = g_EmuThreads.FindLocked(ThreadId))
    {
        return *state;
    }
    return g_EmuThreads.ObserveLocked(ThreadId, cxbx::platform::NativeThread{ ThreadHandle }.SuspendCount());
}
