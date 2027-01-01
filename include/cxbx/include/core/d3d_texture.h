#pragma once

#include "core/xbox_memory.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cxbx::d3d
{

using TexturePalette = std::array<std::uint32_t, 256>;

constexpr bool ValidTextureCoordinateIndex(std::uint32_t value) noexcept
{
    // Texgen modes run from passthrough to object space. Generated coordinates
    // still select a wrap state with the independent low-word index.
    const auto generationMode = value >> 16;
    const auto wrapIndex = value & 0xFFFFu;
    return generationMode <= 4 && wrapIndex < 8;
}

constexpr std::size_t PaletteEntries(std::uint32_t common) noexcept
{
    return 256u >> (common >> 30);
}

// L8 supplies opaque luminance. AL8 replicates luminance into alpha too.
inline void ExpandByteTexture(const std::uint8_t* source, std::size_t count,
                              std::uint8_t* output, bool alphaLuminance,
                              const TexturePalette* palette = nullptr) noexcept
{
    for(std::size_t i = 0; i < count; ++i)
    {
        const std::uint32_t value = source[i];
        const std::uint32_t pixel = palette != nullptr ? (*palette)[value]
                                    : alphaLuminance ? value * 0x01010101u
                                                     : 0xFF000000u | (value * 0x010101u);
        std::memcpy(output + i * sizeof(pixel), &pixel, sizeof(pixel));
    }
}

// A8 stores only coverage. Supply white for the missing color channels.
inline void ExpandAlphaTexture(const std::uint8_t* source, std::size_t count,
                               std::uint8_t* output) noexcept
{
    for(std::size_t i = 0; i < count; ++i)
    {
        const std::uint32_t pixel = (std::uint32_t{source[i]} << 24) | 0x00FFFFFFu;
        std::memcpy(output + i * sizeof(pixel), &pixel, sizeof(pixel));
    }
}

inline std::uint32_t ResourceContentHash(
    const void* data, std::size_t size) noexcept
{
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t hash = 2166136261u;
    for(std::size_t index = 0; index < size; ++index)
    {
        hash ^= bytes[index];
        hash *= 16777619u;
    }
    return hash;
}

inline std::uint32_t Expand565(std::uint16_t color)
{
    const std::uint32_t r = ((color >> 11) & 0x1F) * 255 / 31;
    const std::uint32_t g = ((color >> 5) & 0x3F) * 255 / 63;
    const std::uint32_t b = (color & 0x1F) * 255 / 31;
    return (r << 16) | (g << 8) | b;
}

// Decode one 4x4 DXT block into blockPixels[16] (ARGB). The block is 8
// bytes for DXT1, 16 bytes (alpha half + color half) for DXT2-5.
inline void DecodeDxtBlock(const std::uint8_t* block, std::uint32_t fourCC,
                           std::uint32_t* blockPixels)
{
    const std::uint8_t* colorBlock = fourCC == 0x31545844u ? block : block + 8;

    const std::uint16_t color0 = static_cast<std::uint16_t>(colorBlock[0] | (colorBlock[1] << 8));
    const std::uint16_t color1 = static_cast<std::uint16_t>(colorBlock[2] | (colorBlock[3] << 8));
    const std::uint32_t rgb0 = Expand565(color0);
    const std::uint32_t rgb1 = Expand565(color1);
    const std::uint32_t r0 = rgb0 >> 16 & 0xFF, g0 = rgb0 >> 8 & 0xFF, b0 = rgb0 & 0xFF;
    const std::uint32_t r1 = rgb1 >> 16 & 0xFF, g1 = rgb1 >> 8 & 0xFF, b1 = rgb1 & 0xFF;

    std::uint32_t palette[4];
    palette[0] = 0xFF000000u | rgb0;
    palette[1] = 0xFF000000u | rgb1;
    // DXT2-5 color blocks always use 4-color mode; DXT1 selects punch-through
    // alpha when color0 <= color1.
    if(fourCC != 0x31545844u || color0 > color1)
    {
        palette[2] = 0xFF000000u | (((r0 * 2 + r1) / 3) << 16) |
                     (((g0 * 2 + g1) / 3) << 8) | ((b0 * 2 + b1) / 3);
        palette[3] = 0xFF000000u | (((r0 + r1 * 2) / 3) << 16) |
                     (((g0 + g1 * 2) / 3) << 8) | ((b0 + b1 * 2) / 3);
    }
    else
    {
        palette[2] = 0xFF000000u | (((r0 + r1) / 2) << 16) |
                     (((g0 + g1) / 2) << 8) | ((b0 + b1) / 2);
        palette[3] = 0x00000000u; // punch-through
    }

    for(unsigned int texel = 0; texel < 16; ++texel)
    {
        const std::uint32_t indexBits = colorBlock[4 + texel / 4];
        blockPixels[texel] = palette[(indexBits >> ((texel % 4) * 2)) & 0x3];
    }

    if(fourCC == 0x32545844u || fourCC == 0x33545844u)
    {
        // Explicit 4-bit alpha, low nibble first.
        for(unsigned int texel = 0; texel < 16; ++texel)
        {
            const std::uint8_t pair = block[texel / 2];
            const std::uint32_t alpha = ((texel & 1) ? (pair >> 4) : (pair & 0xF)) * 17u;
            blockPixels[texel] = (blockPixels[texel] & 0x00FFFFFFu) | (alpha << 24);
        }
    }
    else if(fourCC == 0x34545844u || fourCC == 0x35545844u)
    {
        // Interpolated alpha: two endpoints + 16 3-bit codes.
        const std::uint32_t alpha0 = block[0];
        const std::uint32_t alpha1 = block[1];
        std::uint32_t alphaPalette[8];
        alphaPalette[0] = alpha0;
        alphaPalette[1] = alpha1;
        if(alpha0 > alpha1)
        {
            for(std::uint32_t i = 0; i < 6; ++i)
            {
                alphaPalette[2 + i] = ((6 - i) * alpha0 + (i + 1) * alpha1) / 7;
            }
        }
        else
        {
            for(std::uint32_t i = 0; i < 4; ++i)
            {
                alphaPalette[2 + i] = ((4 - i) * alpha0 + (i + 1) * alpha1) / 5;
            }
            alphaPalette[6] = 0;
            alphaPalette[7] = 255;
        }
        unsigned long long codes = 0;
        for(int byteIndex = 5; byteIndex >= 0; --byteIndex)
        {
            codes = (codes << 8) | block[2 + byteIndex];
        }
        for(unsigned int texel = 0; texel < 16; ++texel)
        {
            const std::uint32_t alpha = alphaPalette[(codes >> (texel * 3)) & 0x7];
            blockPixels[texel] = (blockPixels[texel] & 0x00FFFFFFu) | (alpha << 24);
        }
    }
}

// D3D8 reports pixel height but a locked DXT pitch spans four scanlines.
inline constexpr std::uint32_t HostTextureStorageRows(
    std::uint32_t hostFormat, std::uint32_t height) noexcept
{
    switch(hostFormat)
    {
        case 0x31545844: // DXT1
        case 0x32545844: // DXT2
        case 0x33545844: // DXT3
        case 0x34545844: // DXT4
        case 0x35545844: // DXT5
            return height / 4 + (height % 4 != 0);
        default:
            return height;
    }
}

inline constexpr std::size_t CompressedTextureLevelSize(
    std::size_t width, std::size_t height, std::size_t bytesPerBlock) noexcept
{
    if(width == 0 || height == 0)
    {
        return 0;
    }

    const std::size_t blockWidth = (width + 3) / 4;
    const std::size_t blockHeight = (height + 3) / 4;
    return blockWidth * blockHeight * bytesPerBlock;
}

inline constexpr std::size_t CompressedTextureMipChainSize(
    std::size_t width, std::size_t height, std::size_t bytesPerBlock,
    std::size_t levelCount) noexcept
{
    std::size_t size = 0;
    for(std::size_t level = 0; level < levelCount; ++level)
    {
        size += CompressedTextureLevelSize(width, height, bytesPerBlock);
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
    return size;
}

inline constexpr std::size_t TextureMipChainSize(
    std::size_t width, std::size_t height, std::size_t bytesPerPixel,
    std::size_t levelCount) noexcept
{
    std::size_t size = 0;
    for(std::size_t level = 0; level < levelCount; ++level)
    {
        size += width * height * bytesPerPixel;
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
    }
    return size;
}

inline constexpr std::size_t AlignTextureSize(
    std::size_t size, std::size_t alignment) noexcept
{
    return alignment == 0 ? size : ((size + alignment - 1) / alignment) * alignment;
}

inline constexpr std::size_t HostTextureMipLevelCount(
    std::size_t width, std::size_t height, std::size_t requestedLevelCount) noexcept
{
    if(requestedLevelCount == 0 || width == 0 || height == 0)
    {
        return requestedLevelCount;
    }

    std::size_t maximumLevelCount = 1;
    while(width > 1 || height > 1)
    {
        width = width > 1 ? width / 2 : 1;
        height = height > 1 ? height / 2 : 1;
        ++maximumLevelCount;
    }
    return requestedLevelCount < maximumLevelCount ? requestedLevelCount
                                                   : maximumLevelCount;
}

inline constexpr std::uint32_t XboxPhysicalAddress(std::uintptr_t address) noexcept
{
    return cxbx::XboxPhysicalAddress(address);
}

inline constexpr std::uint32_t XboxResourceDataAddress(
    std::uintptr_t baseAddress, std::uint32_t dataOffset,
    bool isPushBuffer) noexcept
{
    const std::uint32_t resolvedAddress =
        static_cast<std::uint32_t>(baseAddress) + dataOffset;
    constexpr std::uint32_t ResourceAddressMask = 0x0FFFFFFFu;
    return isPushBuffer ? resolvedAddress : resolvedAddress & ResourceAddressMask;
}

inline constexpr std::uint32_t XboxResourceHostDataAddress(
    std::uintptr_t baseAddress, std::uint32_t dataOffset,
    bool hasTrackedUnmaskedBacking) noexcept
{
    const std::uint32_t unmaskedAddress =
        static_cast<std::uint32_t>(baseAddress) + dataOffset;
    return hasTrackedUnmaskedBacking
               ? unmaskedAddress
               : XboxResourceDataAddress(baseAddress, dataOffset, false);
}

} // namespace cxbx::d3d
