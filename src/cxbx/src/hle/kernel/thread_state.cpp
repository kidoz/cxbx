// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "kernel_lifecycle.h"
#include <cstdio>
#include <map>

// Handles can be duplicated, so suspend state is shared by host thread ID.
// Keep each logical count change and its host transition atomic.
std::mutex g_EmuThreadSuspendCountsMutex;
static std::map<DWORD, EmuThreadSuspendState> g_EmuThreadSuspendCounts;

EmuThreadSuspendState* EmuFindThreadStateLocked(DWORD id)
{
    const auto entry = g_EmuThreadSuspendCounts.find(id);
    return entry == g_EmuThreadSuspendCounts.end() ? nullptr : &entry->second;
}

void EmuRegisterThreadStateLocked(DWORD id, ULONG count)
{
    // A recycled Windows ID starts with no priority or suspension history.
    g_EmuThreadSuspendCounts[id] = { count, count, false, 0, true };
}

ULONG EmuTrackedThreadCountLocked()
{
    ULONG count = 0;
    for(const auto& [id, state] : g_EmuThreadSuspendCounts)
    {
        count += state.LiveGuest;
    }
    return count;
}

void EmuRegisterInitialThread()
{
    const std::lock_guard lock(g_EmuThreadSuspendCountsMutex);
    EmuRegisterThreadStateLocked(GetCurrentThreadId(), 0);
}

void EmuRetireCurrentThread()
{
    const std::lock_guard lock(g_EmuThreadSuspendCountsMutex);
    g_EmuThreadSuspendCounts.erase(GetCurrentThreadId());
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

// Callers hold g_EmuThreadSuspendCountsMutex.
void EmuTraceSuspendLocked(
    const char* Operation, DWORD TargetThreadId,
    const EmuThreadSuspendState& SuspendState)
{
    if(!EmuSuspendTraceEnabled())
        return;

    printf("SUSP| %-10s target=0x%.04lX by=0x%.04lX logical=%lu host=%lu selfpending=%d\n",
           Operation, TargetThreadId, GetCurrentThreadId(),
           SuspendState.LogicalCount, SuspendState.HostCount,
           SuspendState.SelfSuspendPending ? 1 : 0);

    ULONG Outstanding = 0;
    for(const auto& Entry : g_EmuThreadSuspendCounts)
    {
        if(Entry.second.LogicalCount != 0)
        {
            printf("SUSP|   outstanding tid=0x%.04lX logical=%lu host=%lu\n",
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
    auto Entry = g_EmuThreadSuspendCounts.find(ThreadId);
    if(Entry == g_EmuThreadSuspendCounts.end())
    {
        const ULONG SuspendCount =
            EmuProbeThreadSuspendCount(ThreadHandle);
        Entry = g_EmuThreadSuspendCounts.emplace(
                                            ThreadId,
                                            EmuThreadSuspendState{ SuspendCount, SuspendCount })
                    .first;
    }

    return Entry->second;
}
