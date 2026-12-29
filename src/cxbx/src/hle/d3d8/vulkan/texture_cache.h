// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_TEXTURE_CACHE_H
#define CXBX_TEXTURE_CACHE_H

#include <volk.h>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cxbx::d3d8::vulkan
{
// Keep small 2D working sets resident without multiplying the space
// reserved for large, cube or volume images. Evicting a live image drains
// the command buffer. The extra slots hold at most 128 MiB of texels.
constexpr unsigned int kGeneralTextureSlots = 48;
constexpr unsigned int kSmallTextureBytes = 64 * 1024;
constexpr unsigned int kMediumTextureBytes = 256 * 1024;
constexpr unsigned int kMediumTextureEnd = kGeneralTextureSlots + 256;
constexpr unsigned int kMaxTextures = kMediumTextureEnd + 1024;

struct RendererTexture
{
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    unsigned int width = 0;
    unsigned int height = 0;
    unsigned int hostFormat = 0;
    // 1 for plain 2D entries; 6 with cube=true for cube-map entries (view
    // type CUBE, faces uploaded face-major); depth>1 with volume=true for
    // 3D entries (view type 3D, slices uploaded slice-major).
    unsigned int mipLevels = 1;
    unsigned int layers = 1;
    unsigned int depth = 1;
    bool cube = false;
    bool volume = false;
    bool linearLayout = false;
    unsigned int paletteKey = 0;
    void* key = nullptr;
    unsigned long long lastUse = 0;
    bool uploaded = false;
    unsigned lastUploadFrame = ~0u;
    std::vector<std::uint8_t> source;
};

// Constant-size equality checks let the compiler compare whole vectors on
// i686. A variable-size CRT memcmp orders bytes individually on that target.
// Compare every byte, including the tail of small or odd-sized mip levels.
inline bool TextureBytesEqual(const std::uint8_t* cached, const void* pixels, size_t size)
{
    const auto* source = static_cast<const std::uint8_t*>(pixels);
    constexpr size_t block = 64;
    while(size >= block)
    {
        std::uint32_t a[block / 4], b[block / 4];
        std::memcpy(a, cached, block);
        std::memcpy(b, source, block);
        std::uint32_t differences = 0;
        for(size_t i = 0; i < block / 4; ++i)
        {
            differences |= a[i] ^ b[i];
        }
        if(differences != 0)
        {
            return false;
        }
        cached += block;
        source += block;
        size -= block;
    }
    return size == 0 || std::memcmp(cached, source, size) == 0;
}

// A stage binding outlives a command batch. Only unbound entries can
// be recycled. The caller must drain the batch before replacing an image.
inline RendererTexture* SelectTextureSlot(RendererTexture (&textures)[kMaxTextures],
                                          RendererTexture* const (&bindings)[4], VkDeviceSize levelBytes)
{
    unsigned int begin = 0;
    unsigned int end = kGeneralTextureSlots;
    if(levelBytes != 0 && levelBytes <= kSmallTextureBytes)
    {
        begin = kMediumTextureEnd;
        end = kMaxTextures;
    }
    else if(levelBytes != 0 && levelBytes <= kMediumTextureBytes)
    {
        begin = kGeneralTextureSlots;
        end = kMediumTextureEnd;
    }

    RendererTexture* oldest = nullptr;
    for(unsigned int i = begin; i < end; ++i)
    {
        auto& candidate = textures[i];
        if(candidate.image == VK_NULL_HANDLE)
        {
            return &candidate;
        }
        bool bound = false;
        for(const auto* binding : bindings)
        {
            bound = bound || binding == &candidate;
        }
        if(!bound && (oldest == nullptr || candidate.lastUse < oldest->lastUse))
        {
            oldest = &candidate;
        }
    }
    return oldest;
}
} // namespace cxbx::d3d8::vulkan

#endif
