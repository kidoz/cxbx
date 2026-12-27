#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "thread_suspend.h"
#include "win32/native_thread.h"
#include "win32/native_sync.h"
#include "host_pages.h"
#include "../runtime/runtime_options.h"
#include "guest_memory_range.h"
#include <chrono>
#include <cstdio>

static bool EmuSuspendThreadAtGuestBoundary(HANDLE ThreadHandle)
{
    if(cxbx::runtime::Current().logicalSuspend)
    {
        return false;
    }

    const cxbx::platform::NativeThread thread{ ThreadHandle };
    const auto id = thread.Id();
    if(!id || !thread.IsLocal())
    {
        return false;
    }
    const auto allowed = [id](std::uint32_t ip)
    {
        const auto region = cxbx::kernel::host::QueryRegion(ip);
        const auto base = g_pXbeHeader ? g_pXbeHeader->dwBaseAddr : 0;
        const auto size = g_pXbeHeader ? g_pXbeHeader->dwSizeofImage : 0;
        // A critical region defers kernel APCs, including suspension.
        return cxbx::kernel::GuestExecutionAddress(ip, base, size, region.executable, region.imageMapping) &&
               EmuGetThreadKernelApcDisable(id) == 0;
    };
    std::uint32_t LastEip{};
    if(cxbx::kernel::SuspendAtBoundary(thread, allowed, LastEip))
    {
        return true;
    }

    // Name where the target was parked instead. A thread that is never caught
    // at a guest boundary is sitting in host code -- usually a wait entered on
    // the guest's behalf -- and the caller then records a deferred
    // suspension for the next safe return to guest code.
    if(EmuSuspendTraceEnabled())
    {
        const auto region = cxbx::kernel::host::QueryRegion(LastEip);
        char ModulePath[MAX_PATH] = "<guest/anonymous>";
        if(region.allocationBase)
        {
            GetModuleFileNameA(reinterpret_cast<HMODULE>(region.allocationBase),
                               ModulePath, sizeof(ModulePath));
        }

        printf("SUSP| no-boundary target=0x%.04lX eip=0x%.08lX in=%s\n",
               id, static_cast<ULONG>(LastEip), ModulePath);
        fflush(stdout);
    }

    return false;
}

using cxbx::platform::NativeSync;
using WaitState = EmuThreadSuspendState::WaitState;

void EmuSuspendOtherThread(HANDLE thread, EmuThreadSuspendState& state)
{
    const auto suspend = [&]
    {
        if(state.Wait != WaitState::Idle)
        {
            if(state.Wait == WaitState::Waiting)
            {
                NativeSync{ state.WaitInterrupt.get() }.Set();
                state.Wait = WaitState::Interrupted;
            }
            return false;
        }
        return EmuSuspendThreadAtGuestBoundary(thread);
    };
    state.SuspendOther(suspend);
}

// Equal-priority guest threads share one processor. Let the resumer finish
// its slice before a parked peer consumes pending dispatcher signals.
static thread_local bool pendingHandoff = false;

void EmuYieldGuestTurn()
{
    if(pendingHandoff)
    {
        const std::lock_guard lock(g_EmuThreads.mutex);
        g_EmuThreads.YieldLocked(cxbx::platform::NativeThread::CurrentId());
        pendingHandoff = false;
    }
}

bool EmuResumeThreadState(HANDLE thread, EmuThreadSuspendState& state)
{
    const bool last = state.LogicalCount == 1;
    const bool resumed = state.Resume([thread]
                                      { return cxbx::platform::NativeThread{ thread }.Resume(); });
    if(resumed && last && state.LiveGuest && !cxbx::runtime::Current().logicalSuspend)
    {
        const auto id = cxbx::platform::NativeThread::CurrentId();
        const auto* caller = g_EmuThreads.FindLocked(id);
        if(caller && caller != &state && caller->BaseIncrement >= state.BaseIncrement)
        {
            state.DeferUntilYield(id);
            pendingHandoff = true;
        }
    }
    return resumed;
}

extern "C" UCHAR NTAPI EmuKeGetCurrentIrql();

void EmuWaitForGuestResume()
{
    if(EmuKeGetCurrentIrql() || cxbx::runtime::Current().logicalSuspend)
    {
        return;
    }
    const auto id = cxbx::platform::NativeThread::CurrentId();
    std::unique_lock lock(g_EmuThreads.mutex);
    auto* state = g_EmuThreads.FindLocked(id);
    if(state && state->LiveGuest && state->Pending() && EmuGetThreadKernelApcDisable(id) == 0)
    {
        state->WaitUntilResumed(lock);
    }
}

NTSTATUS EmuWaitForThreadObject(HANDLE object, bool alertable, void* timeout)
{
    const auto id = cxbx::platform::NativeThread::CurrentId();
    if(alertable || EmuKeGetCurrentIrql() || cxbx::runtime::Current().logicalSuspend ||
       EmuGetThreadKernelApcDisable(id))
    {
        return NativeSync{ object }.Wait(alertable, timeout);
    }

    std::int64_t interval{};
    if(timeout && !EmuReadMemory(timeout, &interval, sizeof(interval)))
    {
        return EmuStatusAccessViolation;
    }
    std::unique_lock lock(g_EmuThreads.mutex);
    auto* state = g_EmuThreads.FindLocked(id);
    if(!state || !state->LiveGuest)
    {
        lock.unlock();
        return NativeSync{ object }.Wait(alertable, timeout);
    }
    state->WaitUntilResumed(lock);
    if(!state->WaitInterrupt)
    {
        state->WaitInterrupt = { NativeSync::Event(true, false).handle, [](void* handle)
                                 { NativeSync{ handle }.Close(); } };
        if(!state->WaitInterrupt)
        {
            lock.unlock();
            return NativeSync{ object }.Wait(alertable, timeout);
        }
    }
    // Withdraw the waiter on suspension so an auto-reset event remains
    // pending for runnable threads. Prefer the interrupt if both are set.
    HANDLE handles[]{ state->WaitInterrupt.get(), object };
    using Clock = std::chrono::steady_clock;
    const auto start = interval < 0 ? Clock::now() : Clock::time_point{};
    auto remaining = interval;
    for(;;)
    {
        state->Wait = WaitState::Waiting;
        lock.unlock();
        const auto result = NativeSync::WaitMultiple(handles, 2, false, false, timeout ? &remaining : nullptr);
        lock.lock();
        // Clear under the registry lock even if the object won the race
        // and another thread already resumed us.
        if(state->Wait == WaitState::Interrupted)
        {
            NativeSync{ handles[0] }.Clear();
        }
        state->Wait = WaitState::Idle;
        if(result != WAIT_OBJECT_0)
        {
            return result == WAIT_OBJECT_0 + 1 || result == WAIT_ABANDONED_0 + 1 ? result - 1 : result;
        }
        state->WaitUntilResumed(lock);
        // A restarted relative wait keeps the original deadline.
        if(interval < 0)
        {
            using Tick = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;
            const auto elapsed = std::chrono::duration_cast<Tick>(Clock::now() - start).count();
            remaining = interval + elapsed;
            if(remaining >= 0)
            {
                return WAIT_TIMEOUT;
            }
        }
    }
}
