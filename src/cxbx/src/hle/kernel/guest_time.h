// SPDX-License-Identifier: MIT
#ifndef CXBX_GUEST_TIME_H
#define CXBX_GUEST_TIME_H

#include <chrono>
#include <cstdint>
#include <optional>

namespace cxbx::kernel
{
struct GuestTimeFields
{
    std::int16_t year, month, day, hour, minute, second, milliseconds, weekday;
};
static_assert(sizeof(GuestTimeFields) == 16);

inline constexpr auto GuestEpoch = std::chrono::sys_days{ std::chrono::year{ 1601 } / 1 / 1 };
inline constexpr std::int64_t TicksPerMillisecond = 10000;

constexpr std::optional<std::uint64_t> GuestTimeTicks(GuestTimeFields fields)
{
    using namespace std::chrono;
    if(fields.year < 1601 || fields.month < 1 || fields.month > 12 || fields.day < 1 || fields.day > 31 ||
       fields.hour < 0 || fields.hour > 23 || fields.minute < 0 || fields.minute > 59 ||
       fields.second < 0 || fields.second > 59 || fields.milliseconds < 0 || fields.milliseconds > 999)
    {
        return std::nullopt;
    }
    const auto date = year{ fields.year } / fields.month / fields.day;
    if(!date.ok())
    {
        return std::nullopt;
    }
    // MSVC's minutes representation overflows at 5684-01-24 02:08.
    const auto elapsed = duration_cast<milliseconds>(sys_days(date) - GuestEpoch) +
                         hours(fields.hour) + minutes(fields.minute) + seconds(fields.second) + milliseconds(fields.milliseconds);
    return static_cast<std::uint64_t>(elapsed.count()) * TicksPerMillisecond;
}

constexpr GuestTimeFields DecodeGuestMilliseconds(std::int64_t elapsed)
{
    using namespace std::chrono;
    const auto instant = GuestEpoch + milliseconds(elapsed);
    const auto day = floor<days>(instant);
    // The native wrapper interprets ticks as unsigned. Reduce large dates by
    // Gregorian cycles to keep chrono::year in range before narrowing to SHORT.
    constexpr days cycle{ 146097 };
    const auto cycles = (day - GuestEpoch) / cycle;
    const year_month_day date{ day - cycles * cycle };
    const hh_mm_ss time{ instant - day };
    return { static_cast<std::int16_t>(int(date.year()) + cycles * 400),
             static_cast<std::int16_t>(unsigned(date.month())), static_cast<std::int16_t>(unsigned(date.day())),
             static_cast<std::int16_t>(time.hours().count()), static_cast<std::int16_t>(time.minutes().count()),
             static_cast<std::int16_t>(time.seconds().count()), static_cast<std::int16_t>(time.subseconds().count()),
             static_cast<std::int16_t>(weekday(day).c_encoding()) };
}
} // namespace cxbx::kernel

#endif // CXBX_GUEST_TIME_H
