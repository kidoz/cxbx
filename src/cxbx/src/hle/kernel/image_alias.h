#pragma once

#include <cstdint>

namespace cxbx::kernel
{
// The exclusive end must still fit in a guest address after page rounding.
// A zero byte count is valid only for a whole-allocation release.
[[nodiscard]] constexpr bool ValidImageRequest(std::uint32_t image, std::uint32_t base, std::uint32_t size)
{
    return image != 0 && base >= image && base <= 0xFFFFF000u && size <= 0xFFFFF000u - base;
}

[[nodiscard]] bool IsImageAlias(std::uint32_t image, std::uint32_t base, std::uint32_t size);
[[nodiscard]] std::int32_t AliasImageAllocation(std::uint32_t image, std::uint32_t base, std::uint32_t size, std::uint32_t type, std::uint32_t protect);
} // namespace cxbx::kernel
