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

// Standard 480-line output has 525 total lines per refresh. The Xbox
// reports zero throughout blanking, including the first line of the field.
constexpr unsigned ScanLineAt(Clock::time_point now)
{
    using Line = std::chrono::duration<std::int64_t, std::ratio<1, 60 * 525>>;
    const auto line = std::chrono::floor<Line>(now.time_since_epoch()) - FieldAt(now);
    return line.count() < 480 ? static_cast<unsigned>(line.count()) : 0;
}

constexpr Clock::time_point NextField(Clock::time_point now)
{
    return Clock::time_point(std::chrono::ceil<Clock::duration>(FieldAt(now) + Field{ 1 }));
}
} // namespace cxbx::display
