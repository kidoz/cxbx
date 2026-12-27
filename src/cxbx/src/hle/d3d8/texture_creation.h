// SPDX-License-Identifier: MIT
#ifndef CXBX_TEXTURE_CREATION_H
#define CXBX_TEXTURE_CREATION_H

#include <cstdint>

namespace cxbx::d3d8
{
enum class TextureKind
{
    Flat,
    Volume,
    Cube
};

enum class TextureUse
{
    Managed,
    RenderTarget,
    DepthStencil
};

// The HLE and native device include the same D3D8 enums in different namespaces.
template <class Format>
struct TexturePlan
{
    Format format;
    Format fallback;
    TextureUse use;
    bool overlay;
    bool unsupported;
};

template <class Format>
constexpr TexturePlan<Format> PlanTexture(TextureKind kind, Format converted, std::uint32_t guestFormat,
                                          unsigned levels, bool renderTarget, bool depthStencil, bool lockableArgb)
{
    // Zero is a valid swizzled luminance texture, even though the generic
    // presentation format converter reserves it for an absent surface.
    if(guestFormat == 0)
    {
        converted = Format::D3DFMT_L8;
    }
    TextureUse use = TextureUse::Managed;
    if(kind == TextureKind::Flat)
    {
        // LIN_AL8 and selected one-level ARGB targets need CPU uploads via LockRect.
        const bool cpuUpload = guestFormat == 0x1B || (guestFormat == 0x06 && levels == 1 && lockableArgb);
        if(depthStencil)
        {
            use = TextureUse::DepthStencil;
        }
        else if(renderTarget && !cpuUpload)
        {
            use = TextureUse::RenderTarget;
        }
    }

    const bool depth = converted == Format::D3DFMT_D16 || converted == Format::D3DFMT_D24S8;
    const bool palette = converted == Format::D3DFMT_P8 && kind != TextureKind::Flat;
    const auto format = use == TextureUse::Managed && (depth || palette) ? Format::D3DFMT_X8R8G8B8 : converted;
    const bool yuy2 = converted == Format::D3DFMT_YUY2;
    return { format, use == TextureUse::DepthStencil ? Format::D3DFMT_X8R8G8B8 : format, use,
             yuy2 && kind != TextureKind::Cube, yuy2 && kind == TextureKind::Cube };
}
} // namespace cxbx::d3d8

#endif // CXBX_TEXTURE_CREATION_H
