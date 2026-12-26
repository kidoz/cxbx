// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <utility>
#include <cstdint>
#include <thread>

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

// The native timer worker services one completion at a time. Take drops the
// lock before the guest callback can rearm its own timer or trigger an SEH.
template <class Timer, class Callback>
class TimerQueue
{
  public:
    struct Entry
    {
        Timer timer{};
        Callback callback{};
        std::uint64_t due{};
    };

    bool Schedule(Timer timer, Callback callback, std::int64_t due, std::int64_t now = SystemTicks())
    {
        if(!timer)
        {
            return false;
        }
        // Subtract in unsigned arithmetic so INT64_MIN stays representable.
        const auto ticks = static_cast<std::uint64_t>(due);
        const auto absolute = due < 0 ? static_cast<std::uint64_t>(now) - ticks : ticks;
        const std::lock_guard lock(mutex);
        Entry* slot = nullptr;
        for(auto& entry : entries)
        {
            if(entry.timer == timer)
            {
                slot = &entry;
                break;
            }
            if(!slot && !entry.timer)
            {
                slot = &entry;
            }
        }
        if(!slot)
        {
            return false;
        }
        *slot = { timer, callback, absolute };
        return true;
    }

    Entry Take(std::uint64_t now = SystemTicks())
    {
        const std::lock_guard lock(mutex);
        for(auto& entry : entries)
        {
            if(entry.timer && entry.due <= now)
            {
                return std::exchange(entry, Entry{});
            }
        }
        return {};
    }

  private:
    std::mutex mutex;
    std::array<Entry, 64> entries{};
};
} // namespace cxbx::kernel
