#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace cxbx::usb
{
// Full-speed HID gamepad, one interrupt-IN endpoint. The report carries
// sixteen buttons followed by four signed 8-bit stick axes.
inline constexpr std::uint8_t HidReportDescriptor[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10,
    0x15, 0, 0x25, 1, 0x75, 1, 0x95, 16, 0x81, 2,
    0x05, 1, 0x09, 0x30, 0x09, 0x31, 0x09, 0x33, 0x09, 0x34,
    0x15, 0x80, 0x25, 0x7F, 0x75, 8, 0x95, 4, 0x81, 2, 0xC0
};
inline constexpr std::uint8_t HidConfiguration[] = {
    9, 2, 34, 0, 1, 1, 0, 0x80, 50,
    9, 4, 0, 0, 1, 3, 0, 0, 0,
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, sizeof(HidReportDescriptor), 0,
    7, 5, 0x81, 3, 8, 0, 8
};
inline constexpr std::uint8_t HidDevice[] = {
    18, 1, 0x10, 1, 0, 0, 0, 8, 0xFF, 0xFF, 1, 0, 0, 1, 0, 0, 0, 1
};

// Both configurations advertise IN endpoint 1. Only XID has OUT endpoint 2.
[[nodiscard]] constexpr bool GamepadEndpoint(bool hid, unsigned endpoint, unsigned direction)
{
    return (direction == 2 && endpoint == 1) || (!hid && direction == 1 && endpoint == 2);
}

using HidReport = std::array<std::uint8_t, 6>;

// HID 1.11 section 7.2.4. One idle unit spans four USB frames.
// An unchanged report stays pending indefinitely when the rate is zero.
struct HidIdle
{
    std::uint8_t rate{};
    HidReport last{};
    std::uint16_t frame{};
    bool sent{};

    [[nodiscard]] constexpr bool Due(const HidReport& report, std::uint16_t now) const
    {
        const auto elapsed = static_cast<std::uint16_t>(now - frame);
        return !sent || report != last || (rate && elapsed >= 4u * rate);
    }

    constexpr void Delivered(const HidReport& report, std::uint16_t now)
    {
        last = report;
        frame = now;
        sent = true;
    }
};

// XID has eight pressure-sensitive buttons. Apply the standard Xbox
// analog button threshold before packing them into the second byte.
[[nodiscard]] constexpr HidReport HidInput(std::span<const std::uint8_t, 20> xid)
{
    HidReport result{ xid[2] };
    for(unsigned i = 0; i < 8; ++i)
        if(xid[4 + i] > 30)
            result[1] |= static_cast<std::uint8_t>(1u << i);
    for(unsigned i = 0; i < 4; ++i)
        result[2 + i] = xid[13 + i * 2];
    return result;
}
} // namespace cxbx::usb
