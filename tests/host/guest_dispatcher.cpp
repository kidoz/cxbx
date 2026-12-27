// SPDX-License-Identifier: MIT
#include "guest_dispatcher.h"

#include <atomic>
#include <barrier>
#include <thread>
#include <cstdio>
#include <exception>

using namespace cxbx::kernel;
using namespace std::chrono_literals;

namespace
{
struct Header
{
    std::uint8_t Type;
    std::int32_t SignalState;
};

bool TestDeadlines()
{
    const Deadline now = Deadline{} + 5s;
    const auto wall = std::chrono::system_clock::time_point{};
    constexpr std::int64_t epoch = 116444736000000000;
    const GuestClock clock(now);
    TimerQueue<int, int> timers;
    if(timers.Arm(1, 5, now + 12ms, 0) || timers.Arm(2, 6, now + 5ms, 0) ||
       !timers.Arm(1, 7, now + 15ms, 0) || timers.Take(now + 4ms).timer ||
       timers.Take(now + 5ms).callback != 6 || timers.Take(now + 12ms).timer ||
       timers.Take(now + 15ms).callback != 7 || timers.Take(now + 15ms).timer ||
       timers.Arm(1, 8, WaitDeadline(INT64_MIN, now, wall), 0) || timers.Take(now).timer)
    {
        return false;
    }
    return SystemTicks(wall) == epoch && clock.Counter(now + 2s) == 6750000 &&
           clock.InterruptTime(now + 1ms) == 10000 &&
           WaitDeadline({}, now, wall) == Deadline::max() &&
           WaitDeadline(0, now, wall) == now &&
           WaitDeadline(1, now, wall) == now &&
           WaitDeadline(-10000, now, wall) == now + 1ms &&
           WaitDeadline(epoch + 10000, now, wall) == now + 1ms &&
           WaitDeadline(INT64_MIN, now, wall) == Deadline::max() &&
           WaitDeadline(INT64_MAX, now, wall) == Deadline::max();
}

bool TestRules()
{
    GuestDispatcher<Header> dispatcher;
    Header manual{ 0, 1 }, automatic{ 1, 0 }, semaphore{ 5, 0 }, periodic{ 8, 1 }, timer{ 9, 1 };
    Header* objects[] = { &automatic, &manual, &semaphore };
    const auto poll = [&](auto& set, WaitMode mode)
    { return dispatcher.Wait(set, mode, Deadline{}); };
    if(poll(objects, WaitMode::Any) != 1 || dispatcher.Reset(manual) != 1 ||
       dispatcher.Set(automatic) != 0 || poll(objects, WaitMode::All) != WaitTimedOut ||
       automatic.SignalState != 1 || dispatcher.Set(manual) != 0 ||
       dispatcher.Release(semaphore, 2, 3) != 0 || dispatcher.Release(semaphore, INT32_MAX, 3) != 2 ||
       semaphore.SignalState != 3 || poll(objects, WaitMode::All) != 0 ||
       automatic.SignalState || !manual.SignalState || semaphore.SignalState != 2)
        return false;
    Header* timers[] = { &periodic, &timer };
    Header* twice[] = { &semaphore, &semaphore };
    if(poll(timers, WaitMode::All) != 0 || !periodic.SignalState || timer.SignalState ||
       poll(twice, WaitMode::All) != 0 || semaphore.SignalState ||
       dispatcher.Release(semaphore, 1, 3) != 0 || poll(twice, WaitMode::All) != WaitTimedOut ||
       semaphore.SignalState != 1)
        return false;
    const auto deadline = WaitClock::now() + 2ms;
    return dispatcher.Wait(timers, WaitMode::All, deadline) == WaitTimedOut && WaitClock::now() >= deadline;
}

bool TestContention()
{
    GuestDispatcher<Header> dispatcher;
    Header event{ 1, 0 }, semaphore{ 5, 0 };
    Header* objects[] = { &event, &semaphore };
    std::barrier start(3);
    std::atomic<int> passed = 0;
    const auto worker = [&](std::stop_token stop)
    {
        start.arrive_and_wait();
        if(dispatcher.Wait(objects, WaitMode::All, WaitClock::now() + 2s, nullptr, stop) == 0)
            ++passed;
    };
    std::jthread a(worker), b(worker);
    start.arrive_and_wait();
    dispatcher.Set(event);
    dispatcher.Release(semaphore, 2, 2);
    const auto deadline = WaitClock::now() + 1s;
    while(!passed && WaitClock::now() < deadline)
        std::this_thread::yield();
    a.request_stop();
    b.request_stop();
    a.join();
    b.join();
    if(passed != 1 || event.SignalState != 0 || semaphore.SignalState != 1)
        return false;

    std::stop_source cancelled;
    cancelled.request_stop();
    if(dispatcher.Wait(objects, WaitMode::Any, Deadline::max(), nullptr, cancelled.get_token()) != WaitCancelled ||
       semaphore.SignalState != 1)
        return false;

    std::atomic<bool> woke = false;
    std::thread waiter([&]
                       { woke = dispatcher.Wait(objects, WaitMode::All, WaitClock::now() + 2s) == 0; });
    const auto until = WaitClock::now() + 1s;
    do
    {
        dispatcher.Set(event, true);
        std::this_thread::yield();
    } while(!woke && WaitClock::now() < until);
    waiter.join();
    return woke && !event.SignalState && !semaphore.SignalState;
}

bool TestSuspendedWait()
{
    GuestDispatcher<Header> dispatcher;
    Header first{ 1, 1 }, second{ 1, 1 };
    Header* objects[]{ &first, &second };
    std::atomic_bool suspended = true;
    for(const auto mode : { WaitMode::Any, WaitMode::All })
    {
        if(dispatcher.Wait(objects, mode, Deadline{}, nullptr, {}, &suspended) != WaitTimedOut ||
           !first.SignalState || !second.SignalState)
        {
            return false;
        }
    }
    suspended = false;
    return dispatcher.Wait(objects, WaitMode::All, Deadline{}, nullptr, {}, &suspended) == 0 &&
           !first.SignalState && !second.SignalState;
}

bool TestReentry()
{
    // An I/O callback can satisfy the outer wait while running a nested wait.
    static GuestDispatcher<Header> dispatcher;
    static Header outer{ 1, 0 }, inner{ 1, 1 };
    const auto service = []
    {
        Header* nested[] = { &inner };
        if(dispatcher.Wait(nested, WaitMode::Any, Deadline{}) == 0)
            dispatcher.Set(outer);
    };
    Header* objects[] = { &outer };
    return dispatcher.Wait(objects, WaitMode::Any, WaitClock::now() + 1s, service) == 0 &&
           !inner.SignalState && !outer.SignalState;
}

bool TestCriticalSections()
{
    GuestCriticalSections table;
    auto& lock = table.For(17);
    lock.lock();
    bool recursive = table.For(17).try_lock();
    if(recursive)
        lock.unlock();
    bool excluded = false;
    const auto contender = [&]
    {
        const std::lock_guard independent(table.For(23));
        std::unique_lock attempt(table.For(17), std::try_to_lock);
        excluded = !attempt.owns_lock();
    };
    std::thread other(contender);
    other.join();
    lock.unlock();
    return recursive && excluded;
}
} // namespace

int main()
try
{
    if(!TestDeadlines())
        return 1;
    if(!TestRules())
        return 2;
    if(!TestContention())
        return 3;
    if(!TestReentry())
        return 4;
    if(!TestSuspendedWait())
    {
        return 6;
    }
    return TestCriticalSections() ? 0 : 5;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 10;
}
