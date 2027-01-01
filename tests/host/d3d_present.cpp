#include "core/d3d_present.h"
#include "core/d3d_pixel_shader.h"
#include "core/d3d_texture.h"
#include "core/xbox_memory.h"

#include <cstdio>

constexpr bool CheckXboxRamWindow()
{
    using Window = cxbx::XboxRamWindow;
    constexpr auto page = Window::PageSize;
    constexpr auto begin = Window::Begin;
    constexpr Window early(Window::MinimumBegin, Window::End - Window::MinimumBegin);
    static_assert(early.Shared(Window::MinimumBegin) && !early.Shared(Window::MinimumBegin - 1));
    static_assert(!Window(Window::MinimumBegin - page, 0x100000).Shared(Window::MinimumBegin));
    bool pages[(begin + 0x100000) / page]{};
    Window window(begin, 0x100000);
    if(window.Find(pages, page, 0) != begin || !window.Shared(begin) || window.Shared(window.Limit()))
    {
        return false;
    }
    window.Commit(begin, page);
    pages[begin / page] = true;
    if(window.Find(pages, page, 4 * page) != begin + 4 * page)
    {
        return false;
    }
    window.Exhaust();
    const auto hole = window.Find(pages, page, page);
    Window fallback(0xFFFFF000u, 0x100000);
    fallback.Exhaust();
    return hole == begin + page && window.Reused(hole) && !window.Find(pages, 0x100000, page) &&
           !fallback.Shared(begin) && !fallback.Find(pages, page, page);
}
static_assert(CheckXboxRamWindow());

constexpr bool CheckDescendingWindow()
{
    using Window = cxbx::XboxRamWindow;
    constexpr auto page = Window::PageSize;
    constexpr auto begin = Window::Begin;
    constexpr auto top = begin + 8 * page;
    constexpr Window window(begin, 0x100000);
    bool pages[top / page]{};
    const auto header = top - 4 * page;
    if(window.FindDescending(pages, page, 0, top, header) != header)
        return false;
    pages[header / page] = true;
    return window.FindDescending(pages, 3 * page, 0, top) == header + page &&
           window.FindDescending(pages, page, 0, top, header) == top - page &&
           window.FindDescending(pages, 4 * page, 0, top) == begin &&
           window.FindDescending(pages, page, 2 * page, top, top - page) == top - 2 * page &&
           !window.FindDescending(pages, 5 * page, 0, top) &&
           !window.FindDescending(pages, 0, 0, top) &&
           !window.FindDescending(pages, page, 0, top + page);
}
static_assert(CheckDescendingWindow());

int main()
{
    static_assert(cxbx::d3d::ValidTextureCoordinateIndex(0x00000007u));
    static_assert(cxbx::d3d::ValidTextureCoordinateIndex(0x00030001u));
    static_assert(cxbx::d3d::ValidTextureCoordinateIndex(0x00040007u));
    static_assert(!cxbx::d3d::ValidTextureCoordinateIndex(0x00010008u));
    static_assert(!cxbx::d3d::ValidTextureCoordinateIndex(0x00050000u));
    static_assert(cxbx::d3d::PaletteEntries(0x00030001u) == 256);
    static_assert(cxbx::d3d::PaletteEntries(0xC0030001u) == 32);
    cxbx::d3d::TexturePalette colors{};
    colors[255] = 0x7F543210u;
    const std::uint8_t indices[] = { 0x80, 0xFF };
    std::uint32_t pair[2]{};
    auto* bytes = reinterpret_cast<std::uint8_t*>(pair);
    cxbx::d3d::ExpandByteTexture(indices, 2, bytes, false, &colors);
    if(pair[0] != 0 || pair[1] != colors[255])
        return 1;
    cxbx::d3d::ExpandByteTexture(indices, 2, bytes, true);
    if(pair[0] != 0x80808080u || pair[1] != 0xFFFFFFFFu)
        return 1;
    cxbx::d3d::ExpandByteTexture(indices, 2, bytes, false);
    if(pair[0] != 0xFF808080u || pair[1] != 0xFFFFFFFFu)
        return 1;

    const std::uint8_t coverage[] = { 0, 0x80, 0xFF };
    std::uint32_t alphaPixels[3]{};
    cxbx::d3d::ExpandAlphaTexture(coverage, 3, reinterpret_cast<std::uint8_t*>(alphaPixels));
    if(alphaPixels[0] != 0x00FFFFFFu || alphaPixels[1] != 0x80FFFFFFu ||
       alphaPixels[2] != 0xFFFFFFFFu)
        return 1;

    constexpr bool pages[] = { false, false, true, false, false, true, false, false };
    static_assert(cxbx::FindFreeXboxPages(pages, 1, 8, 2, 1) == 3);
    static_assert(cxbx::FindFreeXboxPages(pages, 1, 8, 2, 2) == 6);
    static_assert(cxbx::FindFreeXboxPages(pages, 1, 7, 2, 2) == 7);
    static_assert(cxbx::FindFreeXboxPages(pages, 1, 8, 3, 1) == 8);

    std::uint32_t pixels[16]{};
    const std::uint8_t bc1[8] = { 0, 0, 0xFF, 0xFF, 0xE4 };
    cxbx::d3d::DecodeDxtBlock(bc1, 0x31545844u, pixels);
    if(pixels[0] != 0xFF000000u || pixels[1] != 0xFFFFFFFFu ||
       pixels[2] != 0xFF7F7F7Fu || pixels[3] != 0)
    {
        std::fputs("DXT1 punch-through alpha or palette mismatch\n", stderr);
        return 1;
    }
    const std::uint8_t bc2[16] = { 0xA3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF8, 0x0F };
    cxbx::d3d::DecodeDxtBlock(bc2, 0x33545844u, pixels);
    if(pixels[0] != 0x33AA0000u || pixels[1] != 0xAAAA0000u)
    {
        std::fputs("DXT3 explicit alpha or four-color palette mismatch\n", stderr);
        return 1;
    }
    const std::uint8_t bc3[16] = { 10, 20, 0x3E, 0, 0, 0, 0, 0, 0x1F, 0 };
    cxbx::d3d::DecodeDxtBlock(bc3, 0x35545844u, pixels);
    if(pixels[0] != 0x000000FFu || pixels[1] != 0xFF0000FFu || pixels[15] != 0x0A0000FFu)
    {
        std::fputs("DXT5 alpha indices or RGB565 blue channel mismatch\n", stderr);
        return 1;
    }

    const unsigned char resourceBytes[] = { 0x00, 0x10, 0x20, 0x30 };
    const unsigned char changedResourceBytes[] = { 0x00, 0x10, 0x21, 0x30 };
    if(cxbx::d3d::ResourceContentHash(nullptr, 0) != 2166136261u ||
       cxbx::d3d::ResourceContentHash(resourceBytes, sizeof(resourceBytes)) !=
           0x4D7A5915u ||
       cxbx::d3d::ResourceContentHash(
           changedResourceBytes, sizeof(changedResourceBytes)) != 0xC777478Cu ||
       cxbx::d3d::ResourceContentHash(resourceBytes, sizeof(resourceBytes)) ==
           cxbx::d3d::ResourceContentHash(
               changedResourceBytes, sizeof(changedResourceBytes)))
    {
        std::fputs("registered resource refreshes must detect changed guest content\n",
                   stderr);
        return 1;
    }

    cxbx::d3d::XboxPixelShaderDefinition pixelShader{};
    pixelShader[53] = 1;
    pixelShader[54] = 1;
    pixelShader[34] = 0xC8200000u;
    pixelShader[45] = 0x000000C0u;
    if(cxbx::d3d::ClassifyPixelShaderFallback(pixelShader) !=
       cxbx::d3d::PixelShaderFallback::Texture)
    {
        std::fputs("a direct T0 combiner must select the texture without diffuse modulation\n",
                   stderr);
        return 1;
    }

    pixelShader = {};
    pixelShader[53] = 2;
    pixelShader[54] = 1;
    pixelShader[34] = 0xC4200000u;
    pixelShader[45] = 0x000000D0u;
    pixelShader[35] = 0xC8CD0000u;
    pixelShader[46] = 0x000100C0u;
    if(cxbx::d3d::ClassifyPixelShaderFallback(pixelShader) !=
       cxbx::d3d::PixelShaderFallback::TextureModulate2X)
    {
        std::fputs("a shifted T0 times lighting combiner must use MODULATE2X\n", stderr);
        return 1;
    }

    pixelShader[54] = 0x21u;
    pixelShader[34] = 0x49450000u;
    if(cxbx::d3d::ClassifyPixelShaderFallback(pixelShader) !=
       cxbx::d3d::PixelShaderFallback::DualTextureModulate2X)
    {
        std::fputs("an active T1 detail combiner must preserve the second texture\n", stderr);
        return 1;
    }

    pixelShader = {};
    pixelShader[53] = 4;
    pixelShader[54] = 0x8001u;
    pixelShader[35] = 0xCBD52035u;
    if(cxbx::d3d::ClassifyPixelShaderFallback(pixelShader) !=
       cxbx::d3d::PixelShaderFallback::TextureModulate2XStage3)
    {
        std::fputs("an active T3 lookup combiner must preserve the stage-3 texture\n", stderr);
        return 1;
    }

    if(cxbx::d3d::PixelShaderSimpleMethodWord(0x00040260u) != 0 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x0004027Cu) != 7 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040288u) != 8 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x0004028Cu) != 9 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040A60u) != 10 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040A6Cu) != 13 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040A9Cu) != 25 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040AA0u) != 26 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040ABCu) != 33 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040AC0u) != 34 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040ADCu) != 41 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00041E40u) != 45 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00041E5Cu) != 52 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00041E60u) != 53 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00041E74u) != 55 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00041E78u) != 56)
    {
        std::fputs("pixel-shader simple methods must map to their combiner dwords\n", stderr);
        return 1;
    }
    if(cxbx::d3d::PixelShaderSimpleMethodWord(0x00041D90u) != -1 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040354u) != -1 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x00040AC2u) != -1 ||
       cxbx::d3d::PixelShaderSimpleMethodWord(0x000402ACu) != -1)
    {
        std::fputs("non-combiner simple methods must not map to combiner dwords\n", stderr);
        return 1;
    }

    if(cxbx::d3d::HostTextureStorageRows(0x31545844, 256) * 512 != 32768 ||
       cxbx::d3d::HostTextureStorageRows(0x32545844, 0) != 0 ||
       cxbx::d3d::HostTextureStorageRows(0x33545844, 1) != 1 ||
       cxbx::d3d::HostTextureStorageRows(0x34545844, 4) != 1 ||
       cxbx::d3d::HostTextureStorageRows(0x35545844, 5) != 2 ||
       cxbx::d3d::HostTextureStorageRows(21, 256) != 256 ||
       cxbx::d3d::CompressedTextureLevelSize(0, 4, 8) != 0 ||
       cxbx::d3d::CompressedTextureLevelSize(4, 0, 8) != 0 ||
       cxbx::d3d::CompressedTextureLevelSize(1, 2, 8) != 8 ||
       cxbx::d3d::CompressedTextureLevelSize(2, 2, 8) != 8 ||
       cxbx::d3d::CompressedTextureLevelSize(4, 4, 8) != 8 ||
       cxbx::d3d::CompressedTextureLevelSize(5, 4, 8) != 16 ||
       cxbx::d3d::CompressedTextureLevelSize(4, 5, 16) != 32 ||
       cxbx::d3d::CompressedTextureMipChainSize(8, 4, 8, 4) != 40 ||
       cxbx::d3d::CompressedTextureMipChainSize(1, 2, 8, 3) != 24 ||
       cxbx::d3d::TextureMipChainSize(128, 128, 2, 1) != 32768 ||
       cxbx::d3d::TextureMipChainSize(8, 4, 2, 4) != 86 ||
       cxbx::d3d::AlignTextureSize(0, 128) != 0 ||
       cxbx::d3d::AlignTextureSize(86, 128) != 128 ||
       cxbx::d3d::AlignTextureSize(32768, 128) != 32768 ||
       cxbx::d3d::HostTextureMipLevelCount(4, 4, 5) != 3 ||
       cxbx::d3d::HostTextureMipLevelCount(4, 2, 6) != 3 ||
       cxbx::d3d::HostTextureMipLevelCount(32, 2, 6) != 6 ||
       cxbx::d3d::HostTextureMipLevelCount(4, 4, 0) != 0)
    {
        std::fputs("texture sizes, alignment, and host mip counts must be valid\n", stderr);
        return 1;
    }

    if(cxbx::d3d::XboxPhysicalAddress(0x80012345u) != 0x00012345u ||
       cxbx::d3d::XboxPhysicalAddress(0xF4012345u) != 0x00012345u ||
       cxbx::d3d::XboxPhysicalAddress(0x03FFFFFFu) != 0x03FFFFFFu)
    {
        std::fputs("Xbox texture aliases must normalize to the 64 MiB physical aperture\n",
                   stderr);
        return 1;
    }

    std::size_t physicalOffset = 0;
    if(!cxbx::XboxPhysicalSpanOffset(0x00001200u, 0x00001000u, 0x1000u, 0x100u,
                                     physicalOffset) ||
       physicalOffset != 0x200u ||
       !cxbx::XboxPhysicalSpanOffset(0x00000100u, 0x03FFF000u, 0x2000u, 0x100u,
                                     physicalOffset) ||
       physicalOffset != 0x1100u ||
       !cxbx::XboxPhysicalSpanOffset(0x00000120u, 0x04000100u, 0x1000u, 0x20u,
                                     physicalOffset) ||
       physicalOffset != 0x20u ||
       cxbx::XboxPhysicalSpanOffset(0x00002000u, 0x00001000u, 0x1000u, 1u,
                                    physicalOffset) ||
       cxbx::XboxPhysicalSpanOffset(0x00001000u, 0x00001000u, 0x1000u, 0u,
                                    physicalOffset))
    {
        std::fputs("physical aliases must resolve only inside tracked allocation spans\n",
                   stderr);
        return 1;
    }

    if(cxbx::d3d::XboxResourceDataAddress(0x528B0000u, 0x00006EB2u, false) !=
           0x028B6EB2u ||
       cxbx::d3d::XboxResourceDataAddress(0x0B210000u, 0x0000D578u, false) !=
           0x0B21D578u ||
       cxbx::d3d::XboxResourceDataAddress(0x528B0000u, 0x00006EB2u, true) !=
           0x528B6EB2u ||
       cxbx::d3d::XboxResourceDataAddress(0xFFFFFFF0u, 0x00000030u, false) !=
           0x00000020u)
    {
        std::fputs("Xbox registered resource addresses must match D3D's UMA mask\n",
                   stderr);
        return 1;
    }

    if(cxbx::d3d::XboxResourceHostDataAddress(0x11D00000u, 0x000254F8u, true) !=
           0x11D254F8u ||
       cxbx::d3d::XboxResourceHostDataAddress(0x11D00000u, 0x000254F8u, false) !=
           0x01D254F8u ||
       cxbx::d3d::XboxResourceHostDataAddress(0x11EDF850u, 0, true) !=
           0x11EDF850u ||
       cxbx::d3d::XboxResourceHostDataAddress(0x11EDF850u, 0, false) !=
           0x01EDF850u ||
       cxbx::d3d::XboxResourceHostDataAddress(0xFFFFFFF0u, 0x00000030u, true) !=
           0x00000020u)
    {
        std::fputs("registered textures and buffers must retain tracked host backing aliases\n",
                   stderr);
        return 1;
    }

    float projected2d[4] = { 0.75f, 1.5f, 6.0f, 3.0f };
    float projected3d[4] = { 0.75f, 1.5f, 6.0f, 3.0f };
    float zeroQ[4] = { 0.75f, 1.5f, 6.0f, 0.0f };
    if(cxbx::d3d::CpuFallbackTextureUsable(false, 0, true, true, true) ||
       cxbx::d3d::CpuFallbackTextureUsable(true, 4, true, true, true) ||
       cxbx::d3d::CpuFallbackTextureUsable(true, 0, false, true, true) ||
       cxbx::d3d::CpuFallbackTextureUsable(true, 0, true, false, true) ||
       cxbx::d3d::CpuFallbackTextureUsable(true, 0, true, true, false) ||
       !cxbx::d3d::CpuFallbackTextureUsable(true, 3, true, true, true) ||
       cxbx::d3d::SelectCpuFallbackMaterial(false, true, false) !=
           cxbx::d3d::CpuFallbackMaterial::PreservePixelShader ||
       cxbx::d3d::SelectCpuFallbackMaterial(false, true, true) !=
           cxbx::d3d::CpuFallbackMaterial::PreservePixelShader ||
       cxbx::d3d::SelectCpuFallbackMaterial(true, true, false) !=
           cxbx::d3d::CpuFallbackMaterial::Diffuse ||
       cxbx::d3d::SelectCpuFallbackMaterial(true, true, true) !=
           cxbx::d3d::CpuFallbackMaterial::TextureModulate ||
       cxbx::d3d::SelectCpuFallbackMaterial(false, false, true) !=
           cxbx::d3d::CpuFallbackMaterial::TextureModulate ||
       cxbx::d3d::CpuFallbackTextureNeedsProjection(0) ||
       !cxbx::d3d::CpuFallbackTextureNeedsProjection(1) ||
       !cxbx::d3d::CpuFallbackTextureNeedsProjection(2) ||
       cxbx::d3d::CpuFallbackTextureNeedsProjection(3) ||
       !cxbx::d3d::ProjectCpuFallbackTextureCoordinates(projected2d, 1) ||
       projected2d[0] != 0.25f || projected2d[1] != 0.5f ||
       projected2d[2] != 6.0f || projected2d[3] != 1.0f ||
       !cxbx::d3d::ProjectCpuFallbackTextureCoordinates(projected3d, 2) ||
       projected3d[2] != 2.0f ||
       cxbx::d3d::ProjectCpuFallbackTextureCoordinates(zeroQ, 1) ||
       zeroQ[0] != 0.75f || zeroQ[3] != 0.0f)
    {
        std::fputs("CPU fallback must preserve translated pixel shaders and only approximate fallbacks\n",
                   stderr);
        return 1;
    }

    constexpr auto steps = cxbx::d3d::PresentSceneSteps();
    if(steps[0] != cxbx::d3d::PresentSceneStep::EndScene ||
       steps[1] != cxbx::d3d::PresentSceneStep::Present ||
       steps[2] != cxbx::d3d::PresentSceneStep::BeginScene)
    {
        std::fputs("D3D8 presentation must end the scene, present, and begin the next\n",
                   stderr);
        return 1;
    }
    if(cxbx::d3d::NextPresentDeadline(100, 0, 16) != 116 ||
       cxbx::d3d::NextPresentDeadline(110, 116, 16) != 116 ||
       cxbx::d3d::NextPresentDeadline(116, 116, 16) != 132 ||
       cxbx::d3d::NextPresentDeadline(149, 116, 16) != 164 ||
       cxbx::d3d::NextPresentDeadline(149, 116, 0) != 116)
    {
        std::fputs("present pacing must advance past elapsed display periods\n", stderr);
        return 1;
    }

    return 0;
}
