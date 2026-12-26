// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_GUEST_DISPATCHER_H
#define CXBX_KERNEL_GUEST_DISPATCHER_H

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>

namespace cxbx::kernel
{
// The guest structure stays at its original address. Map insertions preserve
// references, including the lock held across separate enter/leave thunks.
class GuestCriticalSections
{
  public:
    std::recursive_mutex& For(std::uint32_t address)
    {
        const std::lock_guard lock(mutex);
        return entries[address];
    }

  private:
    std::mutex mutex;
    std::map<std::uint32_t, std::recursive_mutex> entries;
};

using WaitClock = std::chrono::steady_clock;
using Deadline = WaitClock::time_point;
using NtTicks = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;

// Relative intervals are negative. Absolute timestamps count 100 ns units
// from 1601. Convert once so an APC or a spurious wake cannot restart a wait.
inline Deadline WaitDeadline(std::optional<std::int64_t> timeout, Deadline now = WaitClock::now(),
                             std::chrono::system_clock::time_point wall = std::chrono::system_clock::now())
{
    if(!timeout)
        return (Deadline::max)();
    auto ticks = *timeout;
    if(ticks > 0)
    {
        constexpr std::int64_t epoch = 116444736000000000;
        const auto current = std::chrono::duration_cast<NtTicks>(wall.time_since_epoch()).count() + epoch;
        if(ticks <= current)
            return now;
        ticks -= current;
    }
    else if(ticks == (std::numeric_limits<std::int64_t>::min)())
        return (Deadline::max)();
    else
        ticks = -ticks;

    if(ticks >= std::chrono::duration_cast<NtTicks>((Deadline::max)() - now).count())
        return (Deadline::max)();
    return now + std::chrono::ceil<WaitClock::duration>(NtTicks(ticks));
}

enum class WaitMode
{
    All,
    Any
};
inline constexpr int WaitTimedOut = -1;
inline constexpr int WaitCancelled = -2;

// Header is the guest's dispatcher header. Every state transition and every
// consumption of a wait set uses the same mutex. A semaphore needs its exact
// previous count and atomic WaitAll participation, beyond counting_semaphore.
template <class Header>
class GuestDispatcher
{
    using Objects = std::span<Header* const>;
    struct Request
    {
        Objects objects;
        WaitMode mode = WaitMode::Any;
        Deadline deadline;
        const std::stop_token& stop;
        int result = WaitTimedOut;
        Request* next = nullptr;
    };

  public:
    static bool Supports(const Header& header)
    {
        return header.Type == 0 || header.Type == 1 || header.Type == 5 ||
               header.Type == 8 || header.Type == 9;
    }

    std::int32_t Read(const Header& header)
    {
        const std::lock_guard lock(mutex);
        return header.SignalState;
    }

    std::int32_t Set(Header& header, bool pulse = false)
    {
        const std::lock_guard lock(mutex);
        const auto previous = header.SignalState;
        header.SignalState = 1;
        Dispatch();
        if(pulse)
            header.SignalState = 0;
        return previous;
    }

    std::int32_t Reset(Header& header)
    {
        const std::lock_guard lock(mutex);
        const auto previous = header.SignalState;
        header.SignalState = 0;
        return previous;
    }

    std::int32_t Release(Header& header, std::int32_t adjustment, std::int32_t limit)
    {
        const std::lock_guard lock(mutex);
        const auto previous = header.SignalState;
        const auto maximum = limit > 0 ? limit : (std::numeric_limits<std::int32_t>::max)();
        header.SignalState = static_cast<std::int32_t>(std::clamp<std::int64_t>(
            static_cast<std::int64_t>(previous) + adjustment, 0, maximum));
        Dispatch();
        return previous;
    }

    // Only the Windows adapter needs periodic service for IO APCs and direct
    // guest writes. Never hold the dispatcher lock across a guest callback.
    int Wait(Objects objects, WaitMode mode, Deadline deadline, void (*service)() = nullptr,
             std::stop_token stop = {})
    {
        if(objects.empty() || objects.size() > 64)
            return WaitCancelled;
        std::unique_lock lock(mutex);
        Request request{ objects, mode, deadline, stop };
        for(;;)
        {
            if(stop.stop_requested())
                return WaitCancelled;
            if(TryComplete(request))
                return request.result;
            const auto now = WaitClock::now();
            if(now >= deadline)
                return WaitTimedOut;
            const auto wake = service ? (std::min)(deadline, now + std::chrono::milliseconds(1)) : deadline;
            {
                Registration pending(*this, request);
                const auto ready = [&]
                { return request.result >= 0; };
                if(wake == (Deadline::max)())
                    changed.wait(lock, stop, ready);
                else
                    changed.wait_until(lock, stop, wake, ready);
            }
            if(request.result >= 0)
                return request.result;
            if(WaitClock::now() >= deadline)
                return WaitTimedOut;
            if(service && !stop.stop_requested())
            {
                lock.unlock();
                service();
                lock.lock();
            }
        }
    }

  private:
    // Intrusive FIFO. Registrations borrow the waiting thread's stack only
    // while it is blocked. Remove them before callbacks or cancellation.
    struct Registration
    {
        GuestDispatcher& dispatcher;
        Request& request;

        Registration(GuestDispatcher& owner, Request& entry) : dispatcher(owner), request(entry)
        {
            *dispatcher.tail = &request;
            dispatcher.tail = &request.next;
        }
        ~Registration()
        {
            Request** link = &dispatcher.first;
            while(*link != &request)
                link = &(*link)->next;
            *link = request.next;
            if(!request.next)
                dispatcher.tail = link;
            request.next = nullptr;
        }
    };

    static void Consume(Header& header)
    {
        // Notification events and timers stay signalled until reset.
        if(header.Type != 0 && header.Type != 8)
            --header.SignalState;
    }

    static bool TryComplete(Request& request)
    {
        const auto objects = request.objects;
        for(std::size_t i = 0; i < objects.size(); ++i)
        {
            auto& header = *objects[i];
            if(request.mode == WaitMode::Any)
            {
                if(header.SignalState > 0)
                {
                    Consume(header);
                    request.result = static_cast<int>(i);
                    return true;
                }
            }
            else
            {
                if(header.SignalState <= 0)
                    return false;
                // A repeated consumable object must have enough signals.
                if(header.Type != 0 && header.Type != 8 &&
                   std::count(objects.begin(), objects.begin() + i, &header) >= header.SignalState)
                    return false;
            }
        }
        if(request.mode == WaitMode::Any)
            return false;
        for(auto* header : objects)
            Consume(*header);
        request.result = 0;
        return true;
    }

    void Dispatch()
    {
        if(!first)
            return;
        const auto now = WaitClock::now();
        bool completed = false;
        for(auto* entry = first; entry; entry = entry->next)
        {
            if(entry->result < 0 && now < entry->deadline && !entry->stop.stop_requested() && TryComplete(*entry))
                completed = true;
        }
        if(completed)
            changed.notify_all();
    }

    std::mutex mutex;
    std::condition_variable_any changed;
    Request* first = nullptr;
    Request** tail = &first;
};
} // namespace cxbx::kernel

#endif // CXBX_KERNEL_GUEST_DISPATCHER_H
