#pragma once

#include "core/xbox_memory.h"

#include <cstddef>
#include <cstdint>

namespace cxbx::d3d
{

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
