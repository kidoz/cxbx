#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "thread_suspend.h"
#include "guest_clock.h"
#include <condition_variable>
#include "win32/native_thread.h"
#include "win32/native_sync.h"
#include "host_pages.h"
#include "../runtime/runtime_options.h"
#include "guest_memory_range.h"
#include <algorithm>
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
        // WaitAny withdraws the waiter. WaitAll must leave every operand
        // untouched, so close its extra manual-reset gate instead.
        if(state.Wait == WaitState::WaitingAll)
        {
            NativeSync{ state.WaitEvent.get() }.Clear();
            return false;
        }
        if(state.Wait == WaitState::WaitingAny)
        {
            NativeSync{ state.WaitEvent.get() }.Set();
            state.Wait = WaitState::Interrupted;
            return false;
        }
        if(state.Wait == WaitState::Interrupted || state.Wait == WaitState::NativeSlice)
        {
            return false;
        }
        return EmuSuspendThreadAtGuestBoundary(thread);
    };
    state.SuspendOther(suspend);
    state.DispatcherSuspended = true;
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
    if(resumed && last)
    {
        state.DispatcherSuspended = false;
        if(state.Wait == WaitState::WaitingAll)
        {
            NativeSync{ state.WaitEvent.get() }.Set();
        }
    }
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

// The owner keeps its registry entry alive across waits. The dispatcher
// can inspect this flag on a signaling thread without taking a second lock.
const std::atomic_bool* EmuDispatcherSuspension()
{
    const auto id = cxbx::platform::NativeThread::CurrentId();
    if(EmuKeGetCurrentIrql() || cxbx::runtime::Current().logicalSuspend || EmuGetThreadKernelApcDisable(id))
    {
        return nullptr;
    }
    const std::lock_guard lock(g_EmuThreads.mutex);
    const auto* state = g_EmuThreads.FindLocked(id);
    return state && state->LiveGuest ? &state->DispatcherSuspended : nullptr;
}

// A full wait set and the initial atomic signal-and-wait cannot take a
// private interrupt event. Suspend returns only after NT has withdrawn the
// waiter. Re-resolve the entry because a concurrent resume can let it exit.
static std::condition_variable nativeWithdrawal;

void EmuWaitForNativeWithdrawal(DWORD id, std::unique_lock<std::mutex>& lock)
{
    const auto withdrawn = [id]
    {
        const auto* state = g_EmuThreads.FindLocked(id);
        return !state || !state->LogicalCount || state->Wait != WaitState::NativeSlice;
    };
    nativeWithdrawal.wait(lock, withdrawn);
}

static void FinishWaitLocked(EmuThreadSuspendState& state)
{
    if(state.Wait == WaitState::Interrupted || state.Wait == WaitState::WaitingAll)
    {
        NativeSync{ state.WaitEvent.get() }.Clear();
    }
    if(state.Wait == WaitState::NativeSlice)
    {
        nativeWithdrawal.notify_all();
    }
    state.Wait = WaitState::Idle;
}

void EmuEnterGuestApc()
{
    // NT has removed the outer wait before calling us. A guest callback
    // may perform another wait using the same thread's private event.
    {
        const std::lock_guard lock(g_EmuThreads.mutex);
        if(auto* state = g_EmuThreads.FindLocked(cxbx::platform::NativeThread::CurrentId()))
        {
            FinishWaitLocked(*state);
        }
    }
    EmuWaitForGuestResume();
}

NTSTATUS EmuWaitForThreadObjects(HANDLE* objects, ULONG count, bool all, bool alertable, void* timeout, HANDLE signal)
{
    const auto direct = [&]
    {
        if(signal)
        {
            return NativeSync{ signal }.SignalAndWait(objects[0], alertable, timeout);
        }
        return count == 1 ? NativeSync{ objects[0] }.Wait(alertable, timeout)
                          : NativeSync::WaitMultiple(objects, count, all, alertable, timeout);
    };
    const auto id = cxbx::platform::NativeThread::CurrentId();
    if(EmuKeGetCurrentIrql() || cxbx::runtime::Current().logicalSuspend || EmuGetThreadKernelApcDisable(id))
    {
        return direct();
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
        return direct();
    }
    state->WaitUntilResumed(lock);
    using Clock = std::chrono::steady_clock;
    const auto start = interval < 0 ? Clock::now() : Clock::time_point{};
    auto remaining = interval;
    const auto expired = [&]
    {
        if(interval < 0)
        {
            remaining = interval + std::chrono::duration_cast<cxbx::kernel::NtTicks>(Clock::now() - start).count();
            return remaining >= 0;
        }
        return timeout && interval <= cxbx::kernel::SystemTicks();
    };

    if(count < MAXIMUM_WAIT_OBJECTS && !state->WaitEvent)
    {
        state->WaitEvent = { NativeSync::Event(true, false).handle, [](void* handle)
                             { NativeSync{ handle }.Close(); } };
    }

    // Keep all 64 handles in one NT call. For signal-and-wait only the
    // first interval needs the atomic operation. After that it is an
    // ordinary interruptible wait, even if suspension spans the deadline.
    while(signal || count == MAXIMUM_WAIT_OBJECTS || !state->WaitEvent)
    {
        constexpr std::int64_t sliceTicks = 80000; // 8 ms
        auto slice = -sliceTicks;
        bool finalSlice = false;
        if(timeout && (interval < 0 ? remaining >= -sliceTicks
                                    : interval <= cxbx::kernel::SystemTicks() + sliceTicks))
        {
            slice = remaining;
            finalSlice = true;
        }
        state->Wait = WaitState::NativeSlice;
        lock.unlock();
        const auto result = signal ? NativeSync{ signal }.SignalAndWait(objects[0], alertable, &slice)
                                   : NativeSync::WaitMultiple(objects, count, all, alertable, &slice);
        lock.lock();
        FinishWaitLocked(*state);
        if(result != WAIT_TIMEOUT || finalSlice)
        {
            return result;
        }
        signal = nullptr;
        state->WaitUntilResumed(lock);
        if(expired())
        {
            return WAIT_TIMEOUT;
        }
    }
    HANDLE handles[MAXIMUM_WAIT_OBJECTS];
    if(all)
    {
        std::copy_n(objects, count, handles);
        handles[count] = state->WaitEvent.get();
        NativeSync{ handles[count] }.Set();
        state->Wait = WaitState::WaitingAll;
        lock.unlock();
        const auto result = NativeSync::WaitMultiple(handles, count + 1, true, alertable, timeout ? &interval : nullptr);
        lock.lock();
        FinishWaitLocked(*state);
        return result;
    }

    // Prefer suspension over a simultaneously signaled synchronization
    // object. Only object and abandoned indices shift, never APC statuses.
    handles[0] = state->WaitEvent.get();
    std::copy_n(objects, count, handles + 1);
    for(;;)
    {
        state->Wait = WaitState::WaitingAny;
        lock.unlock();
        const auto result = NativeSync::WaitMultiple(handles, count + 1, false, alertable, timeout ? &remaining : nullptr);
        lock.lock();
        FinishWaitLocked(*state);
        if(result != WAIT_OBJECT_0)
        {
            const auto code = static_cast<ULONG>(result);
            const bool indexed = code <= count || (code > WAIT_ABANDONED_0 && code <= WAIT_ABANDONED_0 + count);
            return indexed ? result - 1 : result;
        }
        state->WaitUntilResumed(lock);
        if(expired())
        {
            return WAIT_TIMEOUT;
        }
    }
}
