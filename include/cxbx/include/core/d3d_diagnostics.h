// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

namespace cxbx::d3d
{
// XDK 5849 guest addresses and counter layout, independent of host pointers.
struct DebugGlobals
{
    static constexpr std::uint32_t CounterStart = 0x33a50;
    static constexpr std::uint32_t ApiCounters = 0x33c30;
    static constexpr std::uint32_t StatisticsSize = 0x34344;
    static constexpr std::uint32_t Clear = 21;
    static constexpr std::uint32_t BlockUntilIdle = 18;

    std::uint32_t statistics{};
    std::uint32_t singleStep{};
    std::uint32_t debugCandidate{};

    std::uint32_t Statistics() const noexcept
    {
        return statistics ? statistics : debugCandidate;
    }

    // The profiling library places GetNames after GetStatistics. The debug
    // build has a framed function there. Prefer the stronger accessor pair
    // across all sections and read relocated operands without alignment assumptions.
    void Scan(std::span<const std::uint8_t> code, std::uint32_t base, std::uint32_t size) noexcept
    {
        const auto operand = [](const std::uint8_t* src)
        {
            std::uint32_t value;
            std::memcpy(&value, src, sizeof(value));
            return value;
        };
        for(std::size_t i = 0; i + 22 <= code.size() && (!statistics || !singleStep); ++i)
        {
            const auto* p = code.data() + i;
            if(!statistics && p[0] == 0xb8 && p[5] == 0xc3 &&
               std::all_of(p + 6, p + 16, [](auto b)
                           { return b == 0xcc; }))
            {
                const auto address = operand(p + 1);
                if(size >= StatisticsSize && address >= base && address - base <= size - StatisticsSize)
                {
                    if(p[16] == 0xb8 && p[21] == 0xc3)
                    {
                        statistics = address;
                    }
                    else if(!debugCandidate && p[16] == 0x55 && p[17] == 0x8b && p[18] == 0xec)
                    {
                        debugCandidate = address;
                    }
                }
            }
            if(!singleStep && p[0] == 0xf6 && p[1] == 5 && p[6] == 1 && p[7] == 0x74 &&
               p[9] == 0xf6 && p[10] == 0x86 && operand(p + 11) == 0x8d8 && p[15] == 0xc0)
            {
                const auto address = operand(p + 2);
                if(size >= 4 && address >= base && address - base <= size - 4)
                {
                    singleStep = address;
                }
            }
        }
    }
};

struct PerformanceState
{
    std::uint32_t marker{};
    std::uint32_t depth{};
    std::uint64_t pushBytes{};

    void Reset() noexcept
    {
        pushBytes = depth = 0;
    }

    std::uint32_t SetMarker(std::uint32_t next) noexcept
    {
        return std::exchange(marker, next);
    }

    std::uint32_t BeginEvent() noexcept { return depth++; }
    std::uint32_t EndEvent() noexcept { return depth ? --depth : 0; }
};

// Eight-byte alignment of the final field is part of the 32-bit Xbox ABI.
struct PushBufferInfo
{
    std::uint32_t size, segmentSize, segments, base, limit, padding;
    std::uint64_t written;
};
static_assert(sizeof(PushBufferInfo) == 32);

inline constexpr PushBufferInfo DescribePushBuffer(std::uint32_t address, std::uint32_t bytes, std::uint64_t written) noexcept
{
    return { bytes, bytes, 1, address, address + bytes, 0, written };
}
} // namespace cxbx::d3d
