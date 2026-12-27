// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::kernel
{
struct GuestVirtualRange
{
    std::uint32_t base;
    std::uint32_t size;
};

// Include both partial pages. Detect wrapping before narrowing back to
// guest addresses, including a request covering the entire 4 GiB space.
constexpr GuestVirtualRange CoverGuestPages(std::uint32_t address, std::uint32_t bytes)
{
    constexpr std::uint64_t mask = 4095;
    const auto base = address & ~4095u;
    const auto end = (std::uint64_t{ address } + bytes + mask) & ~mask;
    if(!bytes || end > (1ull << 32) || end - base > UINT32_MAX)
    {
        return {};
    }
    return { base, static_cast<std::uint32_t>(end - base) };
}
} // namespace cxbx::kernel
