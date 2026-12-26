#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "thread_suspend.h"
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
    g_EmuThreadSuspendCounts[id] = { count, count };
}

ULONG EmuTrackedThreadCountLocked()
{
    return static_cast<ULONG>(g_EmuThreadSuspendCounts.size());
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
static bool EmuSuspendTraceEnabled()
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

static bool EmuIsGuestExecutionAddress(ULONG Address)
{
    if(Address < 0x00010000 || Address >= 0x80000000)
    {
        return false;
    }

    MEMORY_BASIC_INFORMATION Memory = {};
    if(VirtualQuery(reinterpret_cast<const void*>(Address), &Memory,
                    sizeof(Memory)) != sizeof(Memory) ||
       Memory.State != MEM_COMMIT)
    {
        return false;
    }

    const DWORD Protection = Memory.Protect & 0xFF;
    if(Protection != PAGE_EXECUTE &&
       Protection != PAGE_EXECUTE_READ &&
       Protection != PAGE_EXECUTE_READWRITE &&
       Protection != PAGE_EXECUTE_WRITECOPY)
    {
        return false;
    }

    // The loaded XBE image is guest code even though it is a real module: the
    // XBE is converted to a PE and run as the main executable, so every address
    // in it answers GetModuleFileNameA. Testing "has no module" alone therefore
    // rejected all ordinary guest code and no suspension could ever take
    // effect -- the guest saw its suspend counts rise while the target kept
    // running. Accept the image range first.
    if(g_pXbeHeader != NULL &&
       Address >= g_pXbeHeader->dwBaseAddr &&
       Address < g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        return true;
    }

    // Guest code also lives in executable anonymous mappings (thunks and
    // memory the title generates itself). Host modules must still run to a
    // guest boundary before they can be suspended safely.
    char ModulePath[MAX_PATH] = {};
    return GetModuleFileNameA(
               static_cast<HMODULE>(Memory.AllocationBase),
               ModulePath, sizeof(ModulePath)) == 0;
}

bool EmuSuspendThreadAtGuestBoundary(HANDLE ThreadHandle)
{
    // Escape hatch (CXBX_SUSPEND_LOGICAL=1): record every suspension as
    // logical-only, the pre-boundary-fix behavior. Soul Calibur 2's
    // self-suspend scheduler wedges black once suspends take real effect --
    // even with the critical-region deferral below -- and needs this while
    // the wedge is investigated.
    {
        static int LogicalOnly = -1;
        if(LogicalOnly < 0)
        {
            char Buffer[8] = {};
            const ::DWORD Length = GetEnvironmentVariableA(
                "CXBX_SUSPEND_LOGICAL", Buffer, sizeof(Buffer));
            LogicalOnly = (Length > 0 && Buffer[0] == '1') ? 1 : 0;
        }
        if(LogicalOnly == 1)
        {
            return false;
        }
    }

    // Suspending host-side emulator or CRT code can strand a lock forever.
    // Retry briefly until the target is executing guest code. If no safe
    // boundary is observed, the caller records a logical-only suspension.
    if(GetThreadId(ThreadHandle) == GetCurrentThreadId())
    {
        return false;
    }

    constexpr ULONG MaximumAttempts = 64;
    ULONG LastEip = 0;
    for(ULONG Attempt = 0; Attempt < MaximumAttempts; ++Attempt)
    {
        const DWORD HostPreviousCount = SuspendThread(ThreadHandle);
        if(HostPreviousCount == (DWORD)-1)
        {
            return false;
        }

        CONTEXT Context = {};
        Context.ContextFlags = CONTEXT_CONTROL;
        if(GetThreadContext(ThreadHandle, &Context) &&
           EmuIsGuestExecutionAddress(Context.Eip) &&
           EmuGetThreadKernelApcDisable(GetThreadId(ThreadHandle)) == 0)
        {
            // Guest code AND outside any critical region. On hardware a
            // suspend is a kernel apc, and apc delivery is deferred while the
            // target holds KernelApcDisable (KeEnterCriticalRegion /
            // RtlEnterCriticalSectionAndRegion) -- suspending such a thread
            // here froze it INSIDE a critical section and wedged every other
            // thread that needed the lock (Soul Calibur 2's self-suspend
            // scheduler went permanently black once suspends took real
            // effect). If no safe window is observed the caller records a
            // logical-only suspension, which is exactly the deferral the
            // hardware would perform.
            return true;
        }
        LastEip = Context.Eip;

        if(ResumeThread(ThreadHandle) == (DWORD)-1)
        {
            return false;
        }
        SwitchToThread();
    }

    // Name where the target was parked instead. A thread that is never caught
    // at a guest boundary is sitting in host code -- usually a wait entered on
    // the guest's behalf -- and the caller then records a logical-only
    // suspension that the guest cannot observe as taking effect.
    if(EmuSuspendTraceEnabled())
    {
        MEMORY_BASIC_INFORMATION Memory = {};
        char ModulePath[MAX_PATH] = "<guest/anonymous>";
        if(VirtualQuery(reinterpret_cast<const void*>(LastEip), &Memory,
                        sizeof(Memory)) == sizeof(Memory))
        {
            GetModuleFileNameA(static_cast<HMODULE>(Memory.AllocationBase),
                               ModulePath, sizeof(ModulePath));
        }

        printf("SUSP| no-boundary target=0x%.04lX eip=0x%.08lX in=%s\n",
               GetThreadId(ThreadHandle), LastEip, ModulePath);
        fflush(stdout);
    }

    return false;
}

bool EmuResumeThreadState(
    HANDLE ThreadHandle, EmuThreadSuspendState& SuspendState)
{
    if(SuspendState.LogicalCount == 0)
    {
        return true;
    }

    if(SuspendState.SelfSuspendPending)
    {
        // The suspending thread publishes its intent before calling the host
        // API. A resumer can arrive in that narrow interval, so wait until the
        // host count becomes observable rather than losing the resume.
        DWORD HostPreviousCount = 0;
        do
        {
            HostPreviousCount = ResumeThread(ThreadHandle);
            if(HostPreviousCount == (DWORD)-1)
            {
                return false;
            }
            if(HostPreviousCount == 0)
            {
                SwitchToThread();
            }
        } while(HostPreviousCount == 0);

        SuspendState.SelfSuspendPending = false;
    }
    // Logical-only suspensions sit above any real host suspension. Resume the
    // host only when the final logical layer covering it is removed.
    else if(SuspendState.HostCount == SuspendState.LogicalCount &&
            SuspendState.HostCount != 0)
    {
        if(ResumeThread(ThreadHandle) == (DWORD)-1)
        {
            return false;
        }
        SuspendState.HostCount--;
    }

    SuspendState.LogicalCount--;
    return true;
}

bool EmuSuspendCurrentThread(
    HANDLE ThreadHandle, std::unique_lock<std::mutex>& Lock,
    EmuThreadSuspendState& SuspendState)
{
    SuspendState.SelfSuspendPending = true;
    Lock.unlock();
    const DWORD HostPreviousCount = SuspendThread(ThreadHandle);
    Lock.lock();
    if(HostPreviousCount == (DWORD)-1)
    {
        SuspendState.SelfSuspendPending = false;
        return false;
    }

    return true;
}
