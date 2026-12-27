// SPDX-License-Identifier: MIT
#include "thread_suspension.h"

#include <semaphore>
#include <thread>

using cxbx::kernel::ThreadSuspension;

static bool TestHostCounts()
{
    ThreadSuspension state(1);
    state.SuspendOther([]
                       { return false; });
    unsigned calls = 0;
    const auto resume = [&]
    { return ++calls > 1; };
    if(!state.Resume(resume) || calls != 0 || state.LogicalCount != 1)
        return false;
    if(state.Resume(resume) || state.HostCount != 1 || state.LogicalCount != 1)
        return false;
    if(!state.Resume(resume) || state.HostCount != 0 || state.LogicalCount != 0)
        return false;
    state.SuspendOther([]
                       { return true; });
    return state.HostCount == 1 && state.Resume(resume) && state.Resume(resume) && calls == 3;
}

static bool TestSuspend(bool self)
{
    constexpr int cycles = 512;
    ThreadSuspension state;
    std::mutex mutex;
    std::binary_semaphore ready(0);
    int completed = 0;
    bool valid = true;
    const auto unexpectedHostCall = [&]
    {
        valid = false;
        return true;
    };
    const auto worker = [&]
    {
        for(int i = 0; i < cycles; ++i)
        {
            std::unique_lock lock(mutex);
            ready.release();
            if(self)
            {
                state.SuspendSelf(lock);
            }
            else
            {
                state.SuspendOther([]
                                   { return false; });
                state.WaitUntilResumed(lock);
            }
            ++completed;
        }
    };
    std::thread thread(worker);
    for(int i = 0; i < cycles; ++i)
    {
        ready.acquire();
        const std::lock_guard lock(mutex);
        valid &= completed == i && state.Parked && state.LogicalCount == 1;
        state.SuspendOther(unexpectedHostCall);
        valid &= state.Resume(unexpectedHostCall) && state.LogicalCount == 1;
        valid &= state.Resume(unexpectedHostCall) && state.LogicalCount == 0;

        state.DeferUntilYield(7);
        state.ReleaseTurn(9);
        valid &= state.Pending();
        state.ReleaseTurn(7);
        valid &= !state.Pending();

        // Suspend again before the notified worker can reacquire the mutex.
        state.SuspendOther(unexpectedHostCall);
        valid &= state.Resume(unexpectedHostCall);
    }
    thread.join();
    return valid && completed == cycles && !state.Parked && state.LogicalCount == 0;
}

static bool TestBusyResumer()
{
    ThreadSuspension state;
    std::mutex mutex;
    std::unique_lock lock(mutex);
    state.DeferUntilYield(7);
    // No yield notification. The guest timer tick must let us run again.
    state.WaitUntilResumed(lock);
    return !state.Pending() && !state.Parked;
}

int main()
{
    return TestHostCounts() && TestSuspend(true) && TestSuspend(false) && TestBusyResumer() ? 0 : 1;
}
