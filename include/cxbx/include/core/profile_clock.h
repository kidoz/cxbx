// SPDX-License-Identifier: MIT
#pragma once
#include <atomic>
#include <cstdint>

namespace cxbx
{
// Keep the stored values trivial across the native x86 FS transition.
using ProfileTime = std::int64_t;
ProfileTime ProfileNow() noexcept;

inline std::uint64_t Milliseconds64() noexcept
{
    return static_cast<std::uint64_t>(ProfileNow() / 1000000);
}

// Preserve modulo-2^32 subtraction for guest counters and input sequences.
inline std::uint32_t Milliseconds32() noexcept
{
    return static_cast<std::uint32_t>(Milliseconds64());
}

inline constexpr ProfileTime XapiFrequency = 733333333;

// Split whole seconds before scaling so sessions longer than 13 seconds
// cannot overflow the intermediate nanosecond product.
constexpr ProfileTime XapiCounter(ProfileTime elapsedNs) noexcept
{
    constexpr ProfileTime second = 1000000000;
    return elapsedNs / second * XapiFrequency + elapsedNs % second * XapiFrequency / second;
}
class ProfileScope
{
  public:
    ProfileScope(bool enabled, std::atomic<ProfileTime>& total) noexcept : accumulator(total), start(enabled ? ProfileNow() : 0) {}
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

    ~ProfileScope()
    {
        if(start)
        {
            accumulator.fetch_add(ProfileNow() - start, std::memory_order_relaxed);
        }
    }

  private:
    std::atomic<ProfileTime>& accumulator;
    ProfileTime start;
};
} // namespace cxbx
