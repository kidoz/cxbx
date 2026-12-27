// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace cxbx::kernel
{
// All transitions use the same registry mutex, including the predicate
// checked when a thread wakes. A thread owns its entry until it exits.
class ThreadSuspension
{
  public:
    explicit ThreadSuspension(std::uint32_t initial = 0)
        : LogicalCount(initial), HostCount(initial) {}

    void SuspendSelf(std::unique_lock<std::mutex>& lock)
    {
        ++LogicalCount;
        WaitUntilResumed(lock);
    }

    bool Pending() const { return LogicalCount || resumer; }

    void DeferUntilYield(std::uint32_t id)
    {
        resumer = id;
        // A guest that never yields still loses its turn after a timer tick.
        deadline = Clock::now() + std::chrono::milliseconds(1);
    }

    void ReleaseTurn(std::uint32_t id)
    {
        if(id == resumer)
        {
            resumer = 0;
            resumed.notify_one();
        }
    }

    // Re-check the count after every handoff. A peer can suspend us
    // again between the final resume and reacquiring the registry lock.
    void WaitUntilResumed(std::unique_lock<std::mutex>& lock)
    {
        while(Pending())
        {
            Parked = true;
            if(LogicalCount)
            {
                resumed.wait(lock);
            }
            else if(Clock::now() >= deadline)
            {
                resumer = 0;
            }
            else
            {
                const auto until = deadline;
                resumed.wait_until(lock, until);
            }
        }
        Parked = false;
    }

    template <class SuspendHost>
    void SuspendOther(SuspendHost suspendHost)
    {
        // A parked thread is already stopped. A further suspension must
        // also cover the interval between notification and reacquiring lock.
        if(!Parked && suspendHost())
        {
            ++HostCount;
        }
        ++LogicalCount;
    }

    template <class ResumeHost>
    bool Resume(ResumeHost resumeHost)
    {
        if(LogicalCount == 0)
        {
            return true;
        }

        // Deferred suspensions sit above any physical host suspension.
        if(HostCount == LogicalCount)
        {
            if(!resumeHost())
            {
                return false;
            }
            --HostCount;
        }
        --LogicalCount;
        if(Parked && LogicalCount == 0)
        {
            resumed.notify_one();
        }
        return true;
    }

    std::uint32_t LogicalCount;
    std::uint32_t HostCount;
    bool Parked = false;

  private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline{};
    std::uint32_t resumer{};
    std::condition_variable resumed;
};
} // namespace cxbx::kernel
