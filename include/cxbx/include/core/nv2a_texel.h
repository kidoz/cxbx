#pragma once

#include <cstdint>

namespace cxbx::nv2a
{
// Kind numbers are also used in texture dumps and the offline sampler.
struct TexelLayout
{
    unsigned bytes;
    unsigned kind;
    bool swizzled;
};

constexpr TexelLayout DecodeTexelLayout(unsigned format)
{
    switch(format)
    {
        case 0x00: return { 1, 4, true }; // Y8
        case 0x13: return { 1, 4, false };
        case 0x02: return { 2, 2, true }; // A1R5G5B5
        case 0x10: return { 2, 2, false };
        case 0x03: return { 2, 7, true }; // X1R5G5B5
        case 0x1C: return { 2, 7, false };
        case 0x04: return { 2, 3, true }; // A4R4G4B4
        case 0x1D: return { 2, 3, false };
        case 0x05: return { 2, 1, true }; // R5G6B5
        case 0x11: return { 2, 1, false };
        case 0x06: return { 4, 0, true };  // A8R8G8B8
        case 0x07: return { 4, 10, true }; // X8R8G8B8
        case 0x12:
        case 0x1E: return { 4, 0, false };
        case 0x0B: return { 1, 5, true }; // Palette index
        case 0x19: return { 1, 8, true }; // A8
        case 0x1F: return { 1, 8, false };
        case 0x1A: return { 2, 9, true }; // A8Y8
        case 0x20: return { 2, 9, false };
        case 0x3F: return { 4, 6, false }; // A8B8G8R8
        default: return {};
    }
}

constexpr std::uint32_t UnpackTexel(std::uint32_t raw, unsigned kind)
{
    switch(kind)
    {
        case 0: return raw;
        case 10: return raw | 0xFF000000u;
        case 1:
            return 0xFF000000u | ((raw & 0xF800u) << 8) | ((raw & 0x07E0u) << 5) | ((raw & 31u) << 3);
        case 2:
        case 7:
        {
            const unsigned alpha = (kind == 7 || (raw & 0x8000u)) ? 0xFF000000u : 0u;
            return alpha | ((raw & 0x7C00u) << 9) | ((raw & 0x03E0u) << 6) | ((raw & 31u) << 3);
        }
        case 3:
            return (((raw & 0xF000u) << 12) | ((raw & 0xF00u) << 8) |
                    ((raw & 0xF0u) << 4) | (raw & 0xFu)) *
                   17u;
        case 4: return 0xFF000000u | ((raw & 255u) * 0x010101u);
        case 6: return (raw & 0xFF00FF00u) | ((raw & 255u) << 16) | ((raw >> 16) & 255u);
        case 8: return (raw << 24) | 0x00FFFFFFu;
        case 9: return ((raw & 0xFF00u) << 16) | ((raw & 255u) * 0x010101u);
        default: return 0;
    }
}
} // namespace cxbx::nv2a
