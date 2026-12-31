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

// The launcher reserves the largest available part of the low arena.
// The allocation lock protects the cursor. Only committed blocks advance it.
class XboxRamWindow
{
  public:
    static constexpr std::uint32_t MinimumBegin = 0x00880000;
    static constexpr std::uint32_t Begin = 0x01000000;
    static constexpr std::uint32_t End = 0x04000000;
    // Only the two high CPU aliases may extend into this overflow arena.
    static constexpr std::uint32_t OverflowEnd = 0x08000000;
    static constexpr std::uint32_t PageSize = 4096;

    constexpr XboxRamWindow(std::uint32_t base, std::uint32_t bytes)
    {
        if(base >= MinimumBegin && base < End && bytes >= 0x00100000 && bytes <= End - base)
        {
            base_ = next_ = base;
            limit_ = base + bytes;
        }
    }

    [[nodiscard]] constexpr std::uint32_t Limit() const { return limit_; }
    [[nodiscard]] constexpr bool Shared(std::uint32_t address) const
    {
        return base_ && address >= base_ && address < limit_;
    }

    template <typename Page, std::size_t N>
    [[nodiscard]] constexpr std::uint32_t Find(const Page (&pages)[N], std::uint32_t bytes,
                                               std::uint32_t alignment) const
    {
        if(!bytes || bytes % PageSize)
        {
            return 0;
        }
        if(alignment < PageSize)
        {
            alignment = PageSize;
        }
        const auto padding = (alignment - next_ % alignment) % alignment;
        if(padding < limit_ - next_ && bytes <= limit_ - next_ - padding)
        {
            return next_ + padding;
        }
        if(!base_ || alignment % PageSize)
        {
            return 0;
        }
        const auto limit = limit_ / PageSize;
        const auto page = FindFreeXboxPages(pages, base_ / PageSize, limit, bytes / PageSize, alignment / PageSize);
        return page < limit ? static_cast<std::uint32_t>(page * PageSize) : 0;
    }

    // A descending arena has no forward cursor. Search the ownership
    // index on every request, including reuse of freed or aligned gaps.
    template <typename Page, std::size_t N>
    [[nodiscard]] constexpr std::uint32_t FindDescending(const Page (&pages)[N], std::uint32_t bytes,
                                                         std::uint32_t alignment, std::uint32_t top,
                                                         std::uint32_t preferred = 0) const
    {
        if(alignment < PageSize)
            alignment = PageSize;
        if(!base_ || !bytes || bytes % PageSize || alignment % PageSize || top % PageSize ||
           top > limit_ || top / PageSize > N)
            return 0;

        if(Shared(preferred) && preferred % alignment == 0 && preferred < top && bytes <= top - preferred)
        {
            const auto first = preferred / PageSize;
            const auto count = bytes / PageSize;
            if(FindFreeXboxPages(pages, first, first + count, count, 1) == first)
                return preferred;
        }

        while(top >= bytes)
        {
            const auto candidate = (top - bytes) / alignment * alignment;
            if(candidate < base_)
                break;
            auto end = candidate + bytes;
            while(end > candidate && !pages[end / PageSize - 1])
                end -= PageSize;
            if(end == candidate)
                return candidate;
            top = end - PageSize;
        }
        return 0;
    }

    [[nodiscard]] constexpr bool Reused(std::uint32_t address) const { return address < next_; }
    constexpr void Commit(std::uint32_t address, std::uint32_t bytes)
    {
        if(address + bytes > next_)
        {
            next_ = address + bytes;
        }
    }
    constexpr void Exhaust() { next_ = limit_; }

  private:
    std::uint32_t base_ = 0;
    std::uint32_t next_ = Begin;
    std::uint32_t limit_ = End;
};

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
