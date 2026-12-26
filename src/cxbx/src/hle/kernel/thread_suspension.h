// SPDX-License-Identifier: MIT
#pragma once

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
        SelfSuspendPending = true;
        resumed.wait(lock, [this]
                     { return LogicalCount == 0; });
        SelfSuspendPending = false;
    }

    template <class SuspendHost>
    void SuspendOther(SuspendHost suspendHost)
    {
        // A parked thread is already stopped. A further suspension must
        // also cover the interval between notification and reacquiring lock.
        if(!SelfSuspendPending && suspendHost())
            ++HostCount;
        ++LogicalCount;
    }

    template <class ResumeHost>
    bool Resume(ResumeHost resumeHost)
    {
        if(LogicalCount == 0)
            return true;

        // Deferred suspensions sit above any physical host suspension.
        if(HostCount == LogicalCount)
        {
            if(!resumeHost())
                return false;
            --HostCount;
        }
        --LogicalCount;
        if(SelfSuspendPending && LogicalCount == 0)
            resumed.notify_one();
        return true;
    }

    std::uint32_t LogicalCount;
    std::uint32_t HostCount;
    bool SelfSuspendPending = false;

  private:
    std::condition_variable resumed;
};
} // namespace cxbx::kernel
