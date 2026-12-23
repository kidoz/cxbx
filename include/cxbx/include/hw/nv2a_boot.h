#pragma once

#include <cstdint>

namespace cxbx::nv2a
{

// Register writes from the 5838 initialization table. This models the 64 MiB
// console where reads above RAM return zero and writes there are discarded.
// The memory probe then leaves bit masks 0Fh and F0h in the two USB PCI slots.
struct BootRegisters
{
    std::uint32_t straps;
    std::uint32_t reg10B8;
    std::uint32_t reg122C;
    std::uint32_t reg1214;
    std::uint32_t pfbCfg0 = 0x03070003u;
    std::uint32_t pfbCfg1 = 0x11448000u;
};

[[nodiscard]] constexpr BootRegisters DecodeBootRegisters(
    std::uint32_t straps, std::uint8_t c0, std::uint8_t c1,
    std::uint8_t c2, std::uint8_t c3) noexcept
{
    // EEPROM C3 is compared for equality. Other values select the default
    // even when both bits in 42h are set.
    straps = (straps & 0xE1F3FFFFu) | 0x80000000u;
    switch(c3)
    {
        case 0x02:
            straps |= 0x00040000u;
            break;
        case 0x40:
            straps |= 0x00080000u;
            break;
        case 0x42:
            straps |= 0x000C0000u;
            break;
        default:
            break;
    }

    return { straps, c2 * 0x01010000u, c1 * 0x01010101u, c0 * 0x01010101u };
}

} // namespace cxbx::nv2a
