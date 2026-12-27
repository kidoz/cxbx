// SPDX-License-Identifier: MIT
#include "core/thread_boundary.h"

#include <barrier>
#include <semaphore>

namespace
{
struct FakeThread
{
    std::atomic<int> suspends{};
    std::atomic<int> resumes{};
    bool current{};
    bool contextValid{ true };
    bool fail{};
    bool resumeFails{};
    std::binary_semaphore* entered{};
    std::binary_semaphore* proceed{};

    bool IsCurrent() const { return current; }
    bool Suspend()
    {
        if(entered)
        {
            entered->release();
            proceed->acquire();
        }
        ++suspends;
        return !fail;
    }
    bool Context(cxbx::X86ThreadContext& context) const
    {
        context.Eip = 0x10000 + suspends;
        return contextValid;
    }
    bool Resume()
    {
        ++resumes;
        return !resumeFails;
    }
};

bool TestBoundary()
{
    using namespace cxbx::kernel;
    static_assert(GuestExecutionAddress(0x10000, 0x10000, 4096, true, true));
    static_assert(!GuestExecutionAddress(0x11000, 0x10000, 4096, true, true));
    static_assert(GuestExecutionAddress(0x11000, 0x10000, 4096, true, false));
    static_assert(!GuestExecutionAddress(0x11000, 0x10000, 4096, false, false));
    static_assert(!GuestExecutionAddress(0x80000000, 0, 0, true, false));
    static_assert(!GuestExecutionAddress(0xffff, 0, 0, true, false));

    FakeThread thread;
    thread.current = true;
    std::uint32_t last{};
    const auto allowed = [](std::uint32_t ip)
    { return ip >= 0x10003; };
    if(SuspendAtBoundary(thread, allowed, last) || thread.suspends != 0)
    {
        return false;
    }
    thread.current = false;
    if(!SuspendAtBoundary(thread, allowed, last) || thread.suspends != 3 || thread.resumes != 2 || last != 0x10002)
    {
        return false;
    }
    thread.Resume();
    thread.contextValid = false;
    if(SuspendAtBoundary(thread, allowed, last) || thread.suspends != 67 || thread.resumes != 67)
    {
        return false;
    }
    thread.fail = true;
    return !SuspendAtBoundary(thread, allowed, last) && thread.suspends == 68 && thread.resumes == 67;
}

bool TestCapture()
{
    using cxbx::kernel::CaptureSuspension;
    FakeThread thread;
    CaptureSuspension failed;
    thread.fail = true;
    if(failed.Begin(thread) || failed.Finish(thread) || thread.resumes != 0)
    {
        return false;
    }
    thread.fail = false;
    CaptureSuspension canceledEarly;
    if(!canceledEarly.Finish(thread) || canceledEarly.Begin(thread) || thread.suspends != 1)
    {
        return false;
    }

    FakeThread retry;
    CaptureSuspension capture;
    retry.resumeFails = true;
    if(!capture.Begin(retry) || capture.Finish(retry))
    {
        return false;
    }
    retry.resumeFails = false;
    if(!capture.Finish(retry) || capture.Finish(retry) || retry.resumes != 2)
    {
        return false;
    }
    CaptureSuspension held;
    if(!held.Begin(thread))
    {
        return false;
    }
    std::barrier start(2);
    bool recovered{};
    std::thread watchdog([&]
                         {
        start.arrive_and_wait();
        recovered = held.Finish(thread); });
    start.arrive_and_wait();
    const bool released = held.Finish(thread);
    watchdog.join();
    if(released == recovered || thread.resumes != 1)
    {
        return false;
    }

    // Recovery arrives while the host is still entering Suspend.
    CaptureSuspension pending;
    std::binary_semaphore entered(0), proceed(0);
    thread.entered = &entered;
    thread.proceed = &proceed;
    bool started{};
    std::thread worker([&]
                       { started = pending.Begin(thread); });
    entered.acquire();
    const bool canceled = pending.Finish(thread) && thread.resumes == 1;
    proceed.release();
    worker.join();
    return canceled && !started && !pending.Finish(thread) && thread.resumes == 2;
}
} // namespace

int main()
{
    return TestBoundary() && TestCapture() ? 0 : 1;
}
