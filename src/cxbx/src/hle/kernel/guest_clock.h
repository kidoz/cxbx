// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>
#include <thread>
#include <vector>

namespace cxbx::kernel
{
using NtTicks = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;

inline std::int64_t SystemTicks(std::chrono::system_clock::time_point now = std::chrono::system_clock::now())
{
    constexpr std::int64_t epoch = 116444736000000000; // 1601 to 1970
    return std::chrono::duration_cast<NtTicks>(now.time_since_epoch()).count() + epoch;
}

class GuestClock
{
  public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::int64_t Frequency = 3375000;
    explicit GuestClock(Clock::time_point origin = Clock::now()) : start(origin) {}

    std::int64_t Counter(Clock::time_point now = Clock::now()) const
    {
        using CounterTicks = std::chrono::duration<std::int64_t, std::ratio<1, Frequency>>;
        return std::chrono::duration_cast<CounterTicks>(now - start).count();
    }

    std::int64_t InterruptTime(Clock::time_point now = Clock::now()) const
    {
        return std::chrono::duration_cast<NtTicks>(now - start).count();
    }

    static void Stall(std::uint32_t microseconds)
    {
        using namespace std::chrono;
        const auto due = Clock::now() + std::chrono::microseconds(microseconds);
        if(microseconds >= 2000)
        {
            std::this_thread::sleep_until(due - milliseconds(1));
        }
        while(Clock::now() < due)
        {
            if(microseconds >= 1000)
            {
                std::this_thread::yield();
            }
        }
    }

  private:
    Clock::time_point start;
};

using WaitClock = std::chrono::steady_clock;
using Deadline = WaitClock::time_point;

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
        const auto current = SystemTicks(wall);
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

// The owner serializes scheduling, cancellation and expiry together with
// guest header updates. Take removes or rearms before returning the callback.
template <class Timer, class Callback>
class TimerQueue
{
  public:
    struct Entry
    {
        Timer timer{};
        Callback callback{};
        Deadline due{};
        std::uint32_t period{};
    };

    bool Arm(Timer timer, Callback callback, Deadline due, std::uint32_t period)
    {
        const auto it = std::ranges::find(entries, timer, &Entry::timer);
        if(it != entries.end())
        {
            *it = { timer, callback, due, period };
            return true;
        }
        entries.push_back({ timer, callback, due, period });
        return false;
    }

    bool Cancel(Timer timer)
    {
        return std::erase_if(entries, [timer](const Entry& entry)
                             { return entry.timer == timer; }) != 0;
    }

    Deadline Next() const
    {
        const auto it = std::ranges::min_element(entries, {}, &Entry::due);
        return it == entries.end() ? (Deadline::max)() : it->due;
    }

    Entry Take(Deadline now)
    {
        const auto it = std::ranges::min_element(entries, {}, &Entry::due);
        if(it == entries.end() || it->due > now)
        {
            return {};
        }
        const Entry result = *it;
        if(it->period)
        {
            it->due = now + std::chrono::milliseconds(it->period);
        }
        else
        {
            entries.erase(it);
        }
        return result;
    }

  private:
    std::vector<Entry> entries;
};
} // namespace cxbx::kernel
