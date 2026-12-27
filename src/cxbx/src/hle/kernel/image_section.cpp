// SPDX-License-Identifier: MIT
#include "image_section.h"
#include "guest_memory_range.h"
#include "host_pages.h"

#include <algorithm>
#include <cstring>

namespace cxbx::kernel
{
namespace
{
std::size_t ImageSpan(const NativeImage& image, std::uintptr_t address, std::size_t bytes)
{
    const auto region = host::QueryRegion(address);
    if(!region.readable || (region.allocationBase && region.allocationBase != image.base))
    {
        return 0;
    }
    return std::min(bytes, region.Remaining(address));
}
} // namespace

bool ReadableImageScan::NextRun()
{
    while(resume_ && resume_ < end_ && width_ && width_ <= end_ - resume_)
    {
        const auto start = resume_;
        // Include matches straddling adjacent regions with different protections.
        const auto bytes = EmuReadablePrefix(reinterpret_cast<const void*>(start), end_ - start);
        const auto gap = start + bytes;
        // A short prefix ends at an inaccessible page. Resume at the next
        // page boundary, even if the previous candidate was unaligned.
        resume_ = gap + std::min(end_ - gap, page::Size - gap % page::Size);
        if(bytes >= width_)
        {
            cursor_ = start;
            stop_ = gap - width_ + 1;
            return true;
        }
    }
    return false;
}

bool NativeImage::Contains(const void* address, std::size_t bytes) const
{
    auto cursor = reinterpret_cast<std::uintptr_t>(address);
    if(!base || !bytes || size > UINTPTR_MAX - base || cursor < base ||
       bytes > size || cursor - base > size - bytes)
    {
        return false;
    }
    while(bytes)
    {
        const auto span = ImageSpan(*this, cursor, bytes);
        if(!span)
        {
            return false;
        }
        cursor += span;
        bytes -= span;
    }
    return true;
}

bool NativeImage::Restore(std::span<std::uint8_t> section, std::span<const std::uint8_t> snapshot) const
{
    // Reject holes before changing the first page. Protection changes can
    // split or coalesce regions, so query each span again as we advance.
    if(snapshot.size() > section.size() || !Contains(section.data(), section.size()))
    {
        return false;
    }
    auto remaining = section;
    while(!remaining.empty())
    {
        auto* address = remaining.data();
        const auto cursor = reinterpret_cast<std::uintptr_t>(address);
        const auto bytes = ImageSpan(*this, cursor, remaining.size());
        const auto offset = cursor % page::Size;
        auto* pageBase = reinterpret_cast<void*>(cursor - offset);
        std::uint32_t previous{};
        if(!bytes || !host::ProtectPages(pageBase, offset + bytes, page::ExecuteReadWrite, &previous))
        {
            return false;
        }
        const auto copied = std::min(bytes, snapshot.size());
        if(copied)
        {
            std::memcpy(address, snapshot.data(), copied);
        }
        std::memset(address + copied, 0, bytes - copied);
        if(!host::ProtectPages(pageBase, offset + bytes, previous))
        {
            return false;
        }
        snapshot = snapshot.subspan(copied);
        remaining = remaining.subspan(bytes);
    }
    return host::FlushCode(section.data(), section.size());
}
} // namespace cxbx::kernel
