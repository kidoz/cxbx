// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>

namespace cxbx::kernel
{
// The guest lock count is -1 while unowned. Only the outermost leave
// clears the thread pointer.
struct CriticalSectionState
{
    std::int32_t count;
    std::int32_t depth;
    std::uint32_t owner;
};
static_assert(sizeof(CriticalSectionState) == 12);

constexpr CriticalSectionState CriticalState(std::uint32_t depth, std::uint32_t thread)
{
    return { static_cast<std::int32_t>(depth - 1), static_cast<std::int32_t>(depth), depth ? thread : 0 };
}

// The Xbox RTL uses counted byte lengths even for UTF-16. The terminator
// occupies capacity but never contributes to Length.
struct RtlString
{
    std::uint16_t length{};
    std::uint16_t capacity{};
    std::uint32_t buffer{};
};
static_assert(sizeof(RtlString) == 8);

constexpr std::uint32_t RtlStringLimit(bool wide)
{
    return wide ? 0xfffc : 0xfffe;
}

constexpr RtlString InitRtlString(std::uint32_t buffer, std::uint32_t bytes, bool wide)
{
    if(!buffer)
    {
        return {};
    }
    const auto length = (std::min)(bytes, RtlStringLimit(wide));
    return { static_cast<std::uint16_t>(length), static_cast<std::uint16_t>(length + (wide ? 2 : 1)), buffer };
}

struct RtlConversion
{
    std::uint32_t status;
    std::uint16_t length;
    std::uint16_t capacity;
    bool write;
};

constexpr RtlConversion PlanRtlConversion(bool toWide, std::uint16_t bytes, std::uint16_t capacity, bool allocate)
{
    constexpr std::uint32_t overflow = 0x80000005;
    const auto length = toWide ? bytes * 2u : bytes / 2u;
    if(length > RtlStringLimit(toWide))
    {
        // The source (argument two) cannot be represented as a counted
        // Unicode string including space for its terminator.
        return { 0xc00000f0u, 0, capacity, false };
    }
    const auto required = static_cast<std::uint16_t>(length + (toWide ? 2 : 1));
    if(allocate || capacity >= required)
    {
        return { 0, static_cast<std::uint16_t>(length), allocate ? required : capacity, true };
    }
    // A short Unicode destination reports the required length without
    // touching the buffer. A short ANSI destination gets a terminated prefix.
    if(toWide || !capacity)
    {
        return { overflow, static_cast<std::uint16_t>(toWide ? length : 0), capacity, false };
    }
    return { overflow, static_cast<std::uint16_t>(capacity - 1), capacity, true };
}

// Match the kernel's single-byte MultiByteToUnicodeN and UnicodeToMultiByteN
// mapping independently of the current host locale.
constexpr std::uint16_t WidenByte(char value)
{
    return static_cast<unsigned char>(value);
}

constexpr char NarrowUnit(std::uint16_t value)
{
    return value <= 0xff ? static_cast<char>(value) : '?';
}

// The N routines convert complete units only and never append a terminator.
constexpr std::uint32_t RtlBufferBytes(bool toWide, std::uint32_t sourceBytes, std::uint32_t capacity)
{
    return toWide ? (std::min)(sourceBytes, capacity / 2) * 2 : (std::min)(sourceBytes / 2, capacity);
}

constexpr std::uint32_t RtlRequiredBytes(bool toWide, std::uint32_t sourceBytes)
{
    return toWide ? sourceBytes * 2 : sourceBytes / 2;
}

template <class Destination, class Source>
constexpr void ConvertRtlUnits(Destination* out, const Source* in, std::size_t count)
{
    for(std::size_t i = 0; i < count; ++i)
    {
        if constexpr(sizeof(Destination) == 2)
        {
            out[i] = WidenByte(in[i]);
        }
        else
        {
            out[i] = NarrowUnit(in[i]);
        }
    }
}

template <class Destination, class Source>
void ConvertRtlString(Destination* out, const Source* in, std::uint16_t bytes)
{
    const auto count = bytes / sizeof(Destination);
    ConvertRtlUnits(out, in, count);
    out[count] = 0;
}
} // namespace cxbx::kernel
