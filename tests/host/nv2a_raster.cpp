#include "core/nv2a_raster.h"
#include "core/nv2a_texel.h"

#include <array>
#include <cstdio>
#include <exception>
#include <limits>

namespace
{
static_assert(cxbx::nv2a::CombineAddTextures(0x80402010, 0x80104020, 0x80000000) == 0x20506030);
static_assert(cxbx::nv2a::CombineAddTextures(0xFFFFFE00, 0xFF010242, 0xFF000000) == 0xFFFFFF42);
static_assert(cxbx::nv2a::MinFilter(0x01060000, 1) == 2);
static_assert(cxbx::nv2a::MinFilter(0x02030000, 2) == 1);
static_assert(cxbx::nv2a::MinFilter(0x04074000, 1) == 1);

using cxbx::nv2a::DecodeMipSampling;
static_assert(DecodeMipSampling(0x02020000, 0).filter == 0);
static_assert(DecodeMipSampling(0x01030000, 0).filter == 1);
static_assert(DecodeMipSampling(0x02040000, 0).filter == 1);
static_assert(DecodeMipSampling(0x01050000, 0).filter == 2);
static_assert(DecodeMipSampling(0x01070000, 0).filter == 0);
constexpr auto sampling = DecodeMipSampling(0x02061F80, 0x80000000u | (0x180u << 18) | (0x380u << 6));
static_assert(sampling.filter == 2 && sampling.bias == -0.5f);
static_assert(sampling.minLod == 0x180 && sampling.maxLod == 0x380);
static_assert(DecodeMipSampling(0x2001, 0xFFFFFFFF).bias == 1.0f / 256.0f);
static_assert(DecodeMipSampling(0x1000, 0).bias == -16.0f);

using cxbx::nv2a::PlanSurfaceClear;
static_assert(PlanSurfaceClear(0x80).attachments == 0 && PlanSurfaceClear(0x80).drawChannels == 8);
static_assert(PlanSurfaceClear(0x83).attachments == 6 && PlanSurfaceClear(0x83).drawChannels == 8);
static_assert(PlanSurfaceClear(0x51).attachments == 2 && PlanSurfaceClear(0x51).drawChannels == 5);
static_assert(PlanSurfaceClear(0xf3).attachments == 7 && PlanSurfaceClear(0xf3).drawChannels == 0);
static_assert(PlanSurfaceClear(0x02).attachments == 4 && PlanSurfaceClear(0x02).drawChannels == 0);

using cxbx::nv2a::ApplyStencilOp;
using cxbx::nv2a::BlendPixel;
using cxbx::nv2a::CompareFragment;
static_assert(BlendPixel(0x80204060, 0xFFFFFFFF, 1, 0, 0x8006) == 0x80204060);
static_assert(BlendPixel(0x80204060, 0xFF103080, 1, 1, 0x800B) == 0x7F000020);
static_assert(BlendPixel(0x80FFFFFF, 0, 0x0302, 0, 0x8006) == 0x40808080);
static_assert(!CompareFragment(0x201, 7, 7) && CompareFragment(0x203, 7, 7));
static_assert(ApplyStencilOp(0x1E02, 255, 0) == 255);
static_assert(ApplyStencilOp(0x8507, 255, 0) == 0);
static_assert(ApplyStencilOp(0x8508, 0, 0) == 255);

using cxbx::nv2a::DecodeTexelLayout;
using cxbx::nv2a::UnpackTexel;
static_assert(UnpackTexel(0x7C00, DecodeTexelLayout(0x02).kind) == 0x00F80000);
static_assert(UnpackTexel(0xFC00, DecodeTexelLayout(0x10).kind) == 0xFFF80000);
static_assert(UnpackTexel(0x7C00, DecodeTexelLayout(0x03).kind) == 0xFFF80000);
static_assert(UnpackTexel(0x8E42, DecodeTexelLayout(0x1D).kind) == 0x88EE4422);
static_assert(UnpackTexel(0xFFFF, DecodeTexelLayout(0x04).kind) == 0xFFFFFFFF);
static_assert(DecodeTexelLayout(0x19).swizzled && DecodeTexelLayout(0x19).bytes == 1);
static_assert(DecodeTexelLayout(0x1C).bytes == 2 && !DecodeTexelLayout(0x1C).swizzled);
static_assert(UnpackTexel(0x80, DecodeTexelLayout(0x19).kind) == 0x80FFFFFF);
static_assert(UnpackTexel(0x104080A0, DecodeTexelLayout(0x07).kind) == 0xFF4080A0);
static_assert(UnpackTexel(0x104080A0, DecodeTexelLayout(0x06).kind) == 0x104080A0);
static_assert(UnpackTexel(0x8090, DecodeTexelLayout(0x1A).kind) == 0x80909090);
static_assert(!DecodeTexelLayout(0xFF).bytes);

constexpr bool Near(float lhs, float rhs)
{
    const float difference = lhs - rhs;
    return difference > -1.0e-6f && difference < 1.0e-6f;
}

bool CheckVertexReuse()
{
    // Two adjacent triangles, a slot collision, then a long degenerate strip.
    constexpr std::array<std::uint32_t, 36> indices{ 3, 1, 2, 2, 1, 65, 65, 2, 1 };
    std::array<std::uint32_t, indices.size()> output{};
    std::array<std::uint32_t, 4> pending{};
    unsigned count = 0;
    unsigned transforms = 0;
    cxbx::nv2a::RasterVertexCache cache;
    const auto copy = [&](std::uint32_t to, std::uint32_t from)
    {
        output[to] = output[from];
    };
    const auto flush = [&]()
    {
        for(unsigned lane = 0; lane < count; ++lane)
        {
            const auto to = pending[lane];
            output[to] = indices[to] + 1;
        }
        count = 0;
        cache.commit(copy);
    };
    for(std::uint32_t i = 0; i < indices.size(); ++i)
    {
        if(!cache.reuse(indices, i, count ? pending[0] : i, copy, flush))
        {
            ++transforms;
            pending[count++] = i;
            if(count == pending.size())
            {
                flush();
            }
        }
    }
    flush();
    for(std::size_t i = 0; i < indices.size(); ++i)
    {
        if(output[i] != indices[i] + 1)
        {
            return false;
        }
    }
    return transforms == 6;
}

} // namespace

int main()
try
{
    static cxbx::nv2a::CompactIndices mesh;
    constexpr std::array strip{ 6u, 3u, 1u, 5u, 5u, 2u, 2u, 6u, 4u, 0u, 1u, 2u, 3u };
    if(!mesh.Build(strip) || mesh.vertices.size() != 7 || mesh.elements.size() != strip.size())
        return 2;
    for(size_t i = 0; i < strip.size(); ++i)
        if(mesh.vertices.at(mesh.elements[i]) != strip[i])
            return 3;
    for(unsigned draw = 0; draw < 65537; ++draw)
    {
        if(!mesh.Build(std::array{ 1u, 2u, 0u, 2u, 0u, 3u }) ||
           mesh.vertices.size() != 4 || mesh.elements[4] != 2)
            return 1;
    }
    for(auto triangle : { std::array{ 65535u, 3u, 2u, 3u, 2u, 1u },
                          std::array{ 1u, 2u, 3u, 3u, 2u, 1u } })
    {
        if(mesh.Build(std::array{ 3u, 65536u, 4u }) || !mesh.Build(triangle) ||
           mesh.elements.size() != triangle.size())
        {
            return 1;
        }
        for(size_t i = 0; i < triangle.size(); ++i)
        {
            if(mesh.vertices.at(mesh.elements[i]) != triangle[i])
            {
                return 1;
            }
        }
    }
    if(!CheckVertexReuse())
    {
        std::fprintf(stderr, "indexed vertex reuse lost a pending or committed result\n");
        return 1;
    }
    static_assert(cxbx::nv2a::AbgrToArgb(0x40123456u) == 0x40563412u);
    static_assert(cxbx::nv2a::TextureAlphaKill(0x4003FFC4u, 0x00FFFFFFu));
    static_assert(!cxbx::nv2a::TextureAlphaKill(0x4003FFC0u, 0x00FFFFFFu));
    static_assert(!cxbx::nv2a::TextureAlphaKill(0x4003FFC4u, 0x01000000u));
    static_assert(cxbx::nv2a::PackRgb565(0xFFFF0000u) == 0xF800u);
    static_assert(cxbx::nv2a::PackRgb565(0x0000FF00u) == 0x07E0u);
    static_assert(cxbx::nv2a::PackRgb565(0xFF0000FFu) == 0x001Fu);
    static_assert(cxbx::nv2a::PackRgb565(0xFF070307u) == 0);
    // Both buffers retain their full height as the menu and HUD clips change.
    constexpr unsigned frameBytes = 2560 * 480;
    static_assert(cxbx::nv2a::IsScanoutBuffer(2 * frameBytes, 0, 2560, 480));
    static_assert(cxbx::nv2a::IsScanoutBuffer(2 * frameBytes, frameBytes, 2560, 480));
    static_assert(!cxbx::nv2a::IsScanoutBuffer(frameBytes, 2560, 2560, 480));
    static_assert(!cxbx::nv2a::IsScanoutBuffer(frameBytes, frameBytes, 2560, 480));
    static_assert(!cxbx::nv2a::IsScanoutBuffer(2560 * 464, 0, 2560, 480));
    static_assert(!cxbx::nv2a::IsScanoutBuffer(frameBytes, 0, 0, 480));
    static_assert(cxbx::nv2a::RasterSpansOverlap(100, 8, 107, 16));
    static_assert(cxbx::nv2a::RasterSpansOverlap(107, 16, 100, 8));
    static_assert(!cxbx::nv2a::RasterSpansOverlap(100, 8, 108, 16));
    static_assert(!cxbx::nv2a::RasterSpansOverlap(100, 0, 100, 16));
    static_assert(cxbx::nv2a::RasterSpansOverlap(UINTPTR_MAX - 3, 4, UINTPTR_MAX, 1));
    static_assert(cxbx::nv2a::ScaleArgb2(0x007F80FFu) == 0x00FEFFFFu);
    static_assert(cxbx::nv2a::AddArgb(0xFE018080u, 0x02017F81u) == 0xFF02FFFFu);
    static_assert(cxbx::nv2a::CombineSpecularModulate(
                      0xFFFFFFFFu, 0x00000800u, 0xFF200000u, 0x00000010u, 0xFFFFFFFFu) ==
                  0xFF401020u);
    static_assert(cxbx::nv2a::CombineMaskedModulate(
                      0xFFFFFFFFu, 0xFFFFFFFFu, 0x40102040u, 0x00000000u, 0x7Fu) ==
                  0x80000000u);
    static_assert(cxbx::nv2a::CombineMaskedModulate(
                      0xFFFFFFFFu, 0xFFFFFFFFu, 0x40102040u, 0x00000000u, 0x80u) ==
                  0x80102040u);
    static_assert(cxbx::nv2a::ModulateArgb(0xFFFFFFFFu, 0x0080A0FFu) == 0x0080A0FFu);
    static_assert(cxbx::nv2a::ModulateArgb(0x808000FFu, 0x80FFFFFFu) == 0x408000FFu);
    static_assert(cxbx::nv2a::ModulateArgb(0xFF010203u, 0xFF808080u) == 0xFF000101u);

    // Include nonzero scissor origins, uneven bands and fewer rows than
    // workers. Every row must be visited once, with no gaps or overlap.
    for(unsigned workers = 1; workers <= 8; ++workers)
    {
        for(int height : { 1, 3, 479, 480 })
        {
            int next = 7;
            for(unsigned slot = 0; slot < workers; ++slot)
            {
                const auto rows = cxbx::nv2a::PartitionRasterRows(7, 7 + height, slot, workers);
                if(rows.first != next || rows.end < rows.first)
                {
                    std::fputs("overlap or gap in parallel raster rows\n", stderr);
                    return 1;
                }
                next = rows.end;
            }
            if(next != 7 + height)
            {
                std::fputs("last raster row missing\n", stderr);
                return 1;
            }
        }
    }

    if(!cxbx::nv2a::CanRasterizeHomogeneousTriangle(1.0f, 0.5f, 2.0f) ||
       cxbx::nv2a::CanRasterizeHomogeneousTriangle(1.0f, -0.5f, 2.0f) ||
       cxbx::nv2a::CanRasterizeHomogeneousTriangle(1.0f, 0.0f, 2.0f) ||
       cxbx::nv2a::CanRasterizeHomogeneousTriangle(
           1.0f, std::numeric_limits<float>::infinity(), 2.0f))
    {
        std::fputs(
            "triangles crossing or behind the camera plane require clipping\n",
            stderr);
        return 1;
    }

    // A screen-space pass-through vertex program may leave oPos.w at zero;
    // that must become a neutral w so the primitive still rasterizes, while a
    // genuine behind-the-viewer w keeps failing the guard.
    if(cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(0.0f) != 1.0f ||
       cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(-0.0f) != 1.0f ||
       cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(2.0f) != 2.0f ||
       cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(-0.5f) != -0.5f)
    {
        std::fputs(
            "only a degenerate screen-space w may be neutralized\n", stderr);
        return 1;
    }

    if(!cxbx::nv2a::CanRasterizeHomogeneousTriangle(
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(0.0f),
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(0.0f),
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(0.0f)) ||
       cxbx::nv2a::CanRasterizeHomogeneousTriangle(
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(-1.0f),
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(1.0f),
           cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(1.0f)))
    {
        std::fputs(
            "a w=0 screen-space primitive must rasterize, a negative one must not\n",
            stderr);
        return 1;
    }

    constexpr auto projected =
        cxbx::nv2a::ProjectTexture2D(0.5f, 0.25f, 2.0f, 0.5f);
    if(!Near(projected.u, 0.25f) || !Near(projected.v, 0.125f) ||
       !Near(projected.interpolationWeight, 1.0f))
    {
        std::fputs("PROJECT2D must divide s and t by q and interpolate with q/w\n",
                   stderr);
        return 1;
    }

    constexpr auto unprojected =
        cxbx::nv2a::ProjectTexture2D(0.5f, 0.25f, 0.0f, 0.5f);
    if(!Near(unprojected.u, 0.5f) || !Near(unprojected.v, 0.25f) ||
       !Near(unprojected.interpolationWeight, 0.5f))
    {
        std::fputs("zero q must preserve legacy texture coordinates\n", stderr);
        return 1;
    }

    cxbx::nv2a::LinearDisplayFilterPass displayFilter = {};
    displayFilter.immediate = true;
    displayFilter.primitive = 5;
    displayFilter.vertexCount = 3;
    displayFilter.sourceOffset = 0x0127C000u;
    displayFilter.sourceFormat = 0x00011229u;
    displayFilter.sourceControl1 = 0x0A000000u;
    displayFilter.sourceImageRect = 0x028003C0u;
    displayFilter.destinationOffset = 0x014D4000u;
    displayFilter.destinationPitch = 2560;
    displayFilter.destinationWidth = 640;
    displayFilter.destinationHeight = 480;
    displayFilter.x[1] = 2560.0f;
    displayFilter.y[2] = 1920.0f;
    displayFilter.u[1] = 2560.0f;
    displayFilter.v[2] = 3415.71435546875f;
    const auto displayFilterPlan =
        cxbx::nv2a::BuildLinearDisplayFilterPlan(displayFilter);
    if(!displayFilterPlan.valid ||
       !Near(displayFilterPlan.sourceWidth, 640.0f) ||
       !Near(displayFilterPlan.sourceHeight, 853.9285888671875f) ||
       !Near(cxbx::nv2a::NormalizeLinearTextureCoordinate(
                 displayFilterPlan.sourceWidth, 640),
             1.0f) ||
       !Near(cxbx::nv2a::NormalizeLinearTextureCoordinate(
                 displayFilterPlan.sourceHeight, 960),
             0.8895089626312256f))
    {
        std::fputs(
            "linear display filter must map its active source into scanout\n",
            stderr);
        return 1;
    }

    displayFilter.sourceControl0 = 0x40000000u;
    if(cxbx::nv2a::BuildLinearDisplayFilterPlan(displayFilter).valid)
    {
        std::fputs("ordinary enabled textures are not display-filter fallbacks\n",
                   stderr);
        return 1;
    }
    displayFilter.sourceControl0 = 0;
    displayFilter.sourceOffset = displayFilter.destinationOffset;
    if(cxbx::nv2a::BuildLinearDisplayFilterPlan(displayFilter).valid)
    {
        std::fputs("display-filter fallback must not sample its destination\n",
                   stderr);
        return 1;
    }
    displayFilter.sourceOffset = 0x0127C000u;
    displayFilter.v[2] = 9000.0f;
    if(cxbx::nv2a::BuildLinearDisplayFilterPlan(displayFilter).valid)
    {
        std::fputs("display-filter source coverage must stay inside its image\n",
                   stderr);
        return 1;
    }

    cxbx::nv2a::PalettedTextPass palettedText = {};
    palettedText.inlineVertices = true;
    palettedText.primitive = 8;
    palettedText.vertexCount = 36;
    palettedText.textureOffset = 0x01E19580u;
    palettedText.textureFormat = 0x0A910B29u;
    palettedText.texturePalette = 0x01E15540u;
    palettedText.blend = true;
    palettedText.blendSourceFactor = 0x0302u;
    palettedText.blendDestinationFactor = 0x0303u;
    palettedText.blendEquation = 0x8006u;
    palettedText.alphaTest = true;
    palettedText.depthTest = true;
    palettedText.normalizedCoordinates = true;
    palettedText.minU = 0.125f;
    palettedText.maxU = 0.875f;
    palettedText.minV = 0.25f;
    palettedText.maxV = 0.75f;
    if(!cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs(
            "disabled context-restored P8 font quads must be recognized\n",
            stderr);
        return 1;
    }

    palettedText.textureControl0 = 0x40000000u;
    if(cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs("enabled P8 textures are not text-state fallbacks\n", stderr);
        return 1;
    }
    palettedText.textureControl0 = 0;
    palettedText.texturePalette = 0;
    if(cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs("paletted text fallback requires a palette\n", stderr);
        return 1;
    }
    palettedText.texturePalette = 0x01E15540u;
    palettedText.blendDestinationFactor = 1;
    if(cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs("paletted text fallback requires source-alpha blending\n",
                   stderr);
        return 1;
    }
    palettedText.blendDestinationFactor = 0x0303u;
    palettedText.maxU = palettedText.minU;
    if(cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs("paletted text fallback requires varying normalized UVs\n",
                   stderr);
        return 1;
    }
    palettedText.maxU = 0.875f;
    palettedText.normalizedCoordinates = false;
    if(cxbx::nv2a::IsLegacyPalettedTextPass(palettedText))
    {
        std::fputs("paletted text fallback rejects non-normalized UV batches\n",
                   stderr);
        return 1;
    }

    if(!cxbx::nv2a::IsFinalCombinerPassthroughR0(
           0x0000000Cu, 0x00001C80u) ||
       cxbx::nv2a::IsFinalCombinerPassthroughR0(
           0x0000000Cu, 0x00001480u))
    {
        std::fputs("only an r0 RGB/alpha final combiner may be bypassed\n",
                   stderr);
        return 1;
    }

    if(cxbx::nv2a::BlendSourceAlpha(0x80FF0000u, 0xFF0000FFu) !=
           0xBF80007Fu ||
       cxbx::nv2a::BlendSourceAlpha(0x00FFFFFFu, 0x12345678u) !=
           0x12345678u ||
       cxbx::nv2a::BlendSourceAlpha(0xFFFFFFFFu, 0x12345678u) !=
           0xFFFFFFFFu)
    {
        std::fputs("source-alpha blend fast path must match ADD blending\n",
                   stderr);
        return 1;
    }

    constexpr std::array<std::uint32_t, 6> narrowSurface = {
        1u,
        2u,
        3u,
        4u,
        5u,
        6u,
    };
    std::array<std::uint32_t, 8> equalWidth{};
    cxbx::nv2a::StretchSurfaceRowsNearest(narrowSurface.data(), 3, 2, 2, equalWidth.data(), 4, 2);
    if(equalWidth != std::array<std::uint32_t, 8>{ 1, 2, 0, 0, 4, 5, 0, 0 })
    {
        return 1;
    }
    std::array<std::uint32_t, 10> stretchedSurface = {};
    cxbx::nv2a::StretchSurfaceRowsNearest(
        narrowSurface.data(), 3, 3, 2,
        stretchedSurface.data(), 5, 5);
    constexpr std::array<std::uint32_t, 10> expectedStretchedSurface = {
        1u,
        1u,
        2u,
        2u,
        3u,
        4u,
        4u,
        5u,
        5u,
        6u,
    };
    if(stretchedSurface != expectedStretchedSurface)
    {
        std::fputs("AA resolve must stretch logical rows to the scanout width\n",
                   stderr);
        return 1;
    }

    constexpr cxbx::nv2a::RasterBounds primitiveBounds = {
        0,
        0,
        640,
        480,
    };
    constexpr cxbx::nv2a::RasterBounds surfaceClip = {
        240,
        200,
        400,
        300,
    };
    constexpr auto clippedBounds =
        cxbx::nv2a::IntersectRasterBounds(primitiveBounds, surfaceClip);
    if(clippedBounds.minX != 240 || clippedBounds.minY != 200 ||
       clippedBounds.maxX != 400 || clippedBounds.maxY != 300 ||
       clippedBounds.Empty() ||
       !cxbx::nv2a::IntersectRasterBounds(
            { 0, 0, 100, 100 }, surfaceClip)
            .Empty())
    {
        std::fputs("raster bounds must honor offset surface clips\n", stderr);
        return 1;
    }

    constexpr auto affineSpan = cxbx::nv2a::BuildAffineQuadSpan(
        0.0f, 10.0f, 30.0f, 20.0f, 0.25f, 0.2f, 0.2f);
    if(!Near(affineSpan.value, 7.0f) || !Near(affineSpan.step, 2.0f) ||
       !cxbx::nv2a::CanUseAffineQuadInterpolation(
           0.5f, 0.5f, 0.5f, 0.5f) ||
       cxbx::nv2a::CanUseAffineQuadInterpolation(
           0.5f, 0.5f, 0.4f, 0.5f) ||
       cxbx::nv2a::CanUseAffineQuadInterpolation(
           0.0f, 0.0f, 0.0f, 0.0f))
    {
        std::fputs("affine quad interpolation must require constant nonzero weights\n",
                   stderr);
        return 1;
    }

    if(cxbx::nv2a::SelectRegisterCombinerOutput(
           64, 0, 0x00010C00u, 17) != 128 ||
       cxbx::nv2a::SelectRegisterCombinerOutput(
           160, 0, 0x00010C00u, 17) != 255 ||
       cxbx::nv2a::SelectRegisterCombinerOutput(
           64, 0, 0x00000C00u, 17) != 64)
    {
        std::fputs("register-combiner mapping must apply once at the selected output\n",
                   stderr);
        return 1;
    }

    cxbx::nv2a::FinalCombinerRegisters registers = {};
    registers.r0 = 0x7A123456u;
    if(cxbx::nv2a::RunFinalCombiner(0x0000000Cu, 0x00001C80u,
                                    registers) != registers.r0)
    {
        std::fputs("Samurai final combiner must preserve r0\n", stderr);
        return 1;
    }

    registers = {};
    registers.primary = 0x80FFFFFFu;
    registers.constant0 = 0x00010101u;
    registers.constant1 = 0x000000FFu;
    registers.texture0 = 0x00FF0000u;
    registers.r0 = 0x44000000u;
    if(cxbx::nv2a::RunFinalCombiner(0x14080201u, 0x00001C00u,
                                    registers) != 0x44810180u)
    {
        std::fputs("final combiner must evaluate A*B+(1-A)*C+D\n", stderr);
        return 1;
    }

    registers = {};
    registers.primary = 0xFF804020u;
    registers.texture0 = 0xFF4080FFu;
    registers.r0 = 0x55000000u;
    if(cxbx::nv2a::RunFinalCombiner(0x200F0000u, 0x04081C00u,
                                    registers) != 0x55202020u)
    {
        std::fputs("final combiner must expose the E*F product\n", stderr);
        return 1;
    }

    return 0;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
