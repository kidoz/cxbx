#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace cxbx::core
{
constexpr std::size_t LogoPixels = 100 * 17;

// The first pixel is reserved. Short runs use one byte and long runs
// use two little-endian bytes with a ten-bit length.
inline std::size_t EncodeLogo(std::span<const std::uint8_t, LogoPixels> pixels,
                              std::span<std::uint8_t, LogoPixels> encoded)
{
    std::size_t used = 0;
    for(std::size_t i = 1; i < pixels.size();)
    {
        const unsigned color = pixels[i] >> 4u;
        unsigned length = 1;
        while(length < 1023 && i + length < pixels.size() &&
              (pixels[i + length] >> 4u) == color)
        {
            ++length;
        }
        if(length <= 7)
        {
            encoded[used++] = static_cast<std::uint8_t>((color << 4u) | (length << 1u) | 1u);
        }
        else
        {
            const unsigned run = (color << 12u) | (length << 2u) | 2u;
            encoded[used++] = static_cast<std::uint8_t>(run);
            encoded[used++] = static_cast<std::uint8_t>(run >> 8u);
        }
        i += length;
    }
    return used;
}

inline void DecodeLogo(std::span<const std::uint8_t> encoded,
                       std::span<std::uint8_t, LogoPixels> pixels)
{
    std::ranges::fill(pixels, 0);
    std::size_t out = 1;
    for(std::size_t i = 0; i < encoded.size() && out < pixels.size(); ++i)
    {
        unsigned run = encoded[i];
        unsigned length = (run >> 1u) & 7u;
        unsigned color = run & 0xf0u;
        if((run & 1u) == 0)
        {
            if((run & 2u) == 0 || i + 1 == encoded.size())
            {
                break;
            }
            run |= static_cast<unsigned>(encoded[++i]) << 8u;
            length = (run >> 2u) & 1023u;
            color = (run >> 8u) & 0xf0u;
        }
        for(unsigned j = 0; j < length && out < pixels.size(); ++j)
        {
            pixels[out++] = static_cast<std::uint8_t>(color);
        }
    }
}
} // namespace cxbx::core
