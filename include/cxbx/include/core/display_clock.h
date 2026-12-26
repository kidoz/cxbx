// SPDX-License-Identifier: MIT
#pragma once

#include <chrono>
#include <cstdint>

namespace cxbx::display
{
using Clock = std::chrono::steady_clock;
using Field = std::chrono::duration<std::int64_t, std::ratio<1, 60>>;

constexpr Field FieldAt(Clock::time_point now)
{
    return std::chrono::floor<Field>(now.time_since_epoch());
}

constexpr Clock::time_point NextField(Clock::time_point now)
{
    return Clock::time_point(std::chrono::ceil<Clock::duration>(FieldAt(now) + Field{ 1 }));
}
} // namespace cxbx::display
