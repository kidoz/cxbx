// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace cxbx::kernel
{
// Native callers own the image mapping and serialize changes. Bound each
// operation to the loader's immutable image extent, even on hosts that
// merge adjacent mappings. The snapshot must be separate from the image.
struct NativeImage
{
    std::uintptr_t base;
    std::size_t size;

    [[nodiscard]] bool Contains(const void* address, std::size_t bytes) const;
    [[nodiscard]] bool Restore(std::span<std::uint8_t> section,
                               std::span<const std::uint8_t> snapshot) const;
};
} // namespace cxbx::kernel
