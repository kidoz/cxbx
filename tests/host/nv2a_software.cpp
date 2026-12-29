// SPDX-License-Identifier: MIT
#include "hw/nv2a_software.h"
#include "core/nv2a_raster.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <memory>

namespace
{
using namespace cxbx::nv2a;
using Word = std::uint32_t;
static_assert(BlendPixel(0xffffffff, 0, 0x8001, 0, 0x8006, 0xff204060) == 0xff204060);
static_assert(BlendPixel(0xffffffff, 0, 0x8002, 0, 0x8006, 0xff204060) == 0x00dfbf9f);
static_assert(BlendPixel(0xffffffff, 0xff0000ff, 0x8003, 0x8004, 0x8006, 0x80000000) == 0xff8080ff);

constexpr Word Red = 0xffff0000;
constexpr Word Black = 0xff000000;
struct Vertex
{
    float x, y, z;
    Word diffuse;
};
} // namespace

int main()
{
    // Five words per row leave a padding word after each four-pixel span.
    std::array<Word, 20> pixels{};
    const std::array<Vertex, 4> vertices{ { { 0, 0, 0, Red }, { 4, 0, 0, Red }, { 4, 4, 0, Red }, { 0, 4, 0, Red } } };
    std::array<std::uint8_t, sizeof(vertices)> data{};
    std::memcpy(data.data(), vertices.data(), data.size());
    const auto gpu = std::make_unique<SoftwareRenderer>(
        [&](Word instance, Word address) -> SoftwareRenderer::Bytes
        {
            if(instance == 1 && !address)
            {
                return { reinterpret_cast<std::uint8_t*>(pixels.data()), sizeof(pixels) };
            }
            if(instance == 2 && address < data.size())
            {
                return std::span(data).subspan(address);
            }
            return {};
        });
    const auto submit = [&](Word method, Word value)
    { gpu->Method(method, value); };
    submit(PgraphSurfaceMethod::SetContextDmaColor, 1);
    submit(PgraphSurfaceMethod::SetSurfacePitch, 20);
    submit(PgraphSurfaceMethod::SetSurfaceClipHorizontal, (2u << 16) | 1);
    submit(PgraphSurfaceMethod::SetSurfaceClipVertical, 4u << 16);
    submit(PgraphSurfaceMethod::SetClearRectHorizontal, 3u << 16);
    submit(PgraphSurfaceMethod::SetClearRectVertical, 3u << 16);
    submit(PgraphSurfaceMethod::SetColorClearValue, Black);
    submit(PgraphRenderStateMethod::SetColorMask, 0);
    submit(PgraphSurfaceMethod::ClearSurface, 0xf0);
    submit(PgraphRenderStateMethod::SetColorMask, 0x01010101);
    submit(PgraphRenderStateMethod::SetBlendEnable, 1);
    submit(PgraphRenderStateMethod::SetBlendSourceFactor, 0x8003);
    submit(PgraphRenderStateMethod::SetBlendDestinationFactor, 1);
    submit(PgraphRenderStateMethod::SetBlendColor, 0x80000000);
    submit(PgraphVertexMethod::SetContextDmaVertexA, 2);
    submit(PgraphVertexMethod::SetVertexDataArrayFormat0, 0x1032);
    submit(PgraphVertexMethod::SetVertexDataArrayOffset0 + 12, 12);
    submit(PgraphVertexMethod::SetVertexDataArrayFormat0 + 12, 0x1040);
    submit(PgraphDrawMethod::SetBeginEnd, 5);
    submit(PgraphDrawMethod::ArrayElement16, 0x00010000);
    submit(PgraphDrawMethod::ArrayElement16, 0x00000002);
    submit(PgraphDrawMethod::ArrayElement16, 0x00030002);
    submit(PgraphDrawMethod::SetBeginEnd, 0);
    for(unsigned i = 0; i < pixels.size(); ++i)
    {
        // A shared edge shaded twice would be full red.
        constexpr std::array expected{ Black, 0xff800000u, 0xff800000u, Black, 0u };
        if(pixels[i] != expected[i % 5])
        {
            std::fprintf(stderr, "Unexpected indexed pixel %u = %08x\n", i, pixels[i]);
            return 1;
        }
    }
    // Window edges are inclusive. Intersect with the narrower surface in X
    // and leave both letterbox rows clear, including the row past the end.
    submit(PgraphRenderStateMethod::SetWindowClipHorizontal, 3u << 16u);
    submit(PgraphRenderStateMethod::SetWindowClipVertical, (2u << 16u) | 1u);
    submit(PgraphSurfaceMethod::ClearSurface, 0xf0);
    submit(PgraphRenderStateMethod::SetBlendEnable, 0);
    submit(PgraphDrawMethod::SetBeginEnd, 5);
    submit(PgraphDrawMethod::ArrayElement16, 0x00010000);
    submit(PgraphDrawMethod::ArrayElement16, 0x00000002);
    submit(PgraphDrawMethod::ArrayElement16, 0x00030002);
    submit(PgraphDrawMethod::SetBeginEnd, 0);
    for(unsigned i = 0; i < pixels.size(); ++i)
    {
        const auto x = i % 5, y = i / 5;
        const bool inside = x >= 1 && x <= 2 && y >= 1 && y <= 2;
        if(pixels[i] != (x == 4 ? 0u : inside ? Red
                                              : Black))
        {
            std::fprintf(stderr, "Unexpected clipped pixel %u = %08x\n", i, pixels[i]);
            return 1;
        }
    }
    const auto before = pixels;
    submit(PgraphVertexMethod::SetVertexDataArrayOffset0, UINT32_MAX - 8);
    submit(PgraphDrawMethod::SetBeginEnd, 5);
    submit(PgraphDrawMethod::DrawArrays, 2u << 24);
    submit(PgraphDrawMethod::SetBeginEnd, 0);
    if(before != pixels)
    {
        std::fputs("Unmapped vertex array changed the target\n", stderr);
        return 1;
    }
    return 0;
}
