#pragma once

#include <cstddef>
#include <cstdint>

namespace cxbx
{

// Search [first, limit) in absolute page numbers. Return limit on failure.
template<typename Page, std::size_t N>
constexpr std::size_t FindFreeXboxPages(const Page (&pages)[N], std::size_t first,
                                       std::size_t limit, std::size_t count,
                                       std::size_t alignment) noexcept
{
    if(limit > N || count == 0 || alignment == 0)
    {
        return limit;
    }
    while(first < limit)
    {
        const auto padding = (alignment - first % alignment) % alignment;
        if(padding >= limit - first || count > limit - first - padding)
        {
            break;
        }
        first += padding;
        std::size_t i = 0;
        while(i < count && !pages[first + i])
        {
            ++i;
        }
        if(i == count)
        {
            return first;
        }
        first += i + 1;
    }
    return limit;
}

inline constexpr std::uint32_t XboxPhysicalAddress(std::uintptr_t address) noexcept
{
    constexpr std::uint32_t XboxRamMask = (64u * 1024u * 1024u) - 1u;
    return static_cast<std::uint32_t>(address) & XboxRamMask;
}

inline constexpr bool XboxPhysicalSpanOffset(
    std::uint32_t physicalAddress, std::uint32_t allocationPhysicalAddress,
    std::size_t allocationSize, std::size_t byteCount, std::size_t& offset) noexcept
{
    constexpr std::uint32_t XboxRamMask = (64u * 1024u * 1024u) - 1u;
    offset = (physicalAddress - allocationPhysicalAddress) & XboxRamMask;
    return byteCount != 0 && offset < allocationSize &&
           byteCount <= allocationSize - offset;
}

} // namespace cxbx
