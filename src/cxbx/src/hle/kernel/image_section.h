// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace cxbx::kernel
{
// Iterate every start address where a pattern fits in readable memory.
// The loader keeps mappings stable during each scan. Never reuse the scan
// across image changes or guest execution.
class ReadableImageScan
{
  public:
    ReadableImageScan(std::uintptr_t base, std::uintptr_t end, std::size_t width)
        : resume_(base), end_(end), width_(width) {}

    [[nodiscard]] std::uintptr_t Next()
    {
        if(cursor_ == stop_ && !NextRun())
        {
            return 0;
        }
        return cursor_++;
    }

  private:
    bool NextRun();

    std::uintptr_t cursor_{};
    std::uintptr_t stop_{};
    std::uintptr_t resume_;
    std::uintptr_t end_;
    std::size_t width_;
};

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
