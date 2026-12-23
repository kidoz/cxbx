#pragma once

#include <cstdint>

namespace cxbx::runtime::alias
{
// Titles using the overflow window address the same bytes through physical
// GPU offsets and mapped CPU addresses. Both ranges are half-open.
inline constexpr std::uint32_t MapBase = 0x80000000u;
inline constexpr std::uint32_t PhysicalBegin = 0x04000000u;
inline constexpr std::uint32_t PhysicalEnd = 0x08000000u;
inline constexpr std::uint32_t HostBegin = MapBase + PhysicalBegin;
inline constexpr std::uint32_t HostEnd = MapBase + PhysicalEnd;

[[nodiscard]] constexpr bool ContainsPhysical(std::uint32_t address)
{
    return address >= PhysicalBegin && address < PhysicalEnd;
}
[[nodiscard]] constexpr bool ContainsHost(std::uint32_t address)
{
    return address >= HostBegin && address < HostEnd;
}
} // namespace cxbx::runtime::alias
