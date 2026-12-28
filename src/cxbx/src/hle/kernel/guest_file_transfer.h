// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>

namespace cxbx::kernel
{
constexpr std::uint32_t FileOptions(std::uint32_t options, bool trailingSeparator)
{
    // A trailing separator implies FILE_DIRECTORY_FILE unless explicitly excluded.
    return trailingSeparator && !(options & 0x40) ? options | 1u : options;
}

// Only the read, write and delete bits describe sharing. The Sands of
// Time also passes 0x20000000 when reopening the disc archive, which
// Windows rejects as an invalid share mode.
constexpr std::uint32_t FileShareAccess(std::uint32_t share)
{
    return share & 0x7u;
}

constexpr bool SynchronousFile(std::uint32_t options)
{
    return (options & 0x30) != 0;
}

// Bit zero suppresses completion port delivery and is not part of the handle.
constexpr std::uint32_t FileEvent(std::uint32_t value)
{
    return value & ~1u;
}

struct FileSegments
{
    static constexpr std::uint32_t Page = 4096;
    std::uint32_t length;
    bool segmented;

    constexpr std::uint32_t Count() const
    {
        return segmented ? length / Page + (length % Page != 0) : (length != 0);
    }

    struct Slice
    {
        std::uint32_t offset;
        std::uint32_t size;
    };

    // Index by page so a short last page at UINT32_MAX never wraps the offset.
    constexpr Slice operator[](std::uint32_t index) const
    {
        const auto offset = index * Page;
        return segmented ? Slice{ offset, (std::min)(Page, length - offset) } : Slice{ 0, length };
    }
};
} // namespace cxbx::kernel
