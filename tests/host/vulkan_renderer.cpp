// GPU integration coverage linked to the production Vulkan renderer. This
// deliberately bypasses guest boot and D3D8. Opt in with CXBX_TEST_VULKAN=1;
// an enabled run requires a working Windows Vulkan device (no silent fallback).
#include "host_backend.h"
#include "hw/nv2a_pgraph_render_state.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_renderer.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace vk = cxbx::d3d8::vulkan;

namespace
{
constexpr unsigned int Width = 640;
constexpr unsigned int Height = 480;
constexpr unsigned int NoAttribute = 0xFFFFFFFFu;
constexpr std::uint32_t Red = 0xFFFF0000u;
constexpr std::uint32_t Green = 0xFF00FF00u;
constexpr std::uint32_t Blue = 0xFF0000FFu;

struct Vertex
{
    float x, y, z, rhw;
    std::uint32_t color;
    float u, v;
};

std::array<Vertex, 6> Quad(float x, float y, std::uint32_t color, float z = 0.5f)
{
    return { { { x, y, z, 1, color, 0, 0 },
               { x + 16, y, z, 1, color, 1, 0 },
               { x, y + 16, z, 1, color, 0, 1 },
               { x + 16, y, z, 1, color, 1, 0 },
               { x + 16, y + 16, z, 1, color, 1, 1 },
               { x, y + 16, z, 1, color, 0, 1 } } };
}

bool Draw(float x, float y, std::uint32_t color, float z = 0.5f)
{
    const auto vertices = Quad(x, y, color, z);
    return vk::RendererDrawUP(4, 2, vertices.data(), sizeof(Vertex),
                              offsetof(Vertex, color), offsetof(Vertex, u),
                              0, NoAttribute);
}

void BindTintShader()
{
    // One combiner: r0 = C0 * diffuse. C0 maps to runtime constant 7.
    std::array<std::uint32_t, 60> shader = {};
    shader[53] = 1;
    shader[34] = 0x01040000;
    shader[0] = 0x11140000;
    shader[45] = shader[26] = 0x00000C00;
    shader[57] = 7;
    vk::RendererSetPixelShader(shader.data());
}

bool Pixel(unsigned int x, unsigned int y, std::uint32_t expected, bool checkAlpha = false,
           unsigned int tolerance = 0)
{
    std::vector<std::uint32_t> pixels(Width * Height);
    if(!vk::RendererReadMainTarget(pixels.data(), Width * 4))
    {
        std::fprintf(stderr, "readback failed\n");
        return false;
    }
    const auto mask = checkAlpha ? 0xFFFFFFFFu : 0xFFFFFFu;
    const auto actual = pixels[y * Width + x] & mask;
    bool matches = true;
    for(unsigned int shift = 0; shift < (checkAlpha ? 32u : 24u); shift += 8)
    {
        const auto a = (actual >> shift) & 255u;
        const auto e = (expected >> shift) & 255u;
        matches = matches && (a > e ? a - e : e - a) <= tolerance;
    }
    if(!matches)
    {
        std::fprintf(stderr, "pixel (%u,%u): expected %06X, got %06X\n",
                     x, y, expected & mask, actual);
        return false;
    }
    return true;
}

bool Run(const char* scenario, HWND window)
{
    vk::RendererClear(1, Blue, 1, 0);
    if(std::strcmp(scenario, "vertex") == 0)
    {
        // An XYZ point sprite carries a diameter and no diffuse or UVs.
        // Its generated coordinates should span the stage-3 texture.
        const float sprite[] = { 80, 80, 0.5f, 1, 16 };
        const std::uint32_t texels[] = { Red, Green };
        int key = 0;
        using cxbx::d3d8::TextureStateTarget;
        const cxbx::d3d8::TextureStageUpdate states[] = {
            { 3, 1, TextureStateTarget::Combiner, 0, 1 },
            { 3, 1, TextureStateTarget::Combiner, 0, 2 },
            { 3, 2, TextureStateTarget::Combiner, 1, 2 },
            { 3, 3, TextureStateTarget::Mirror, 0, 1 },
        };
        vk::RendererApplyTextureStates(states);
        if(!vk::RendererSetTexture(3, &key, texels, 8, 2, 1, 21) ||
           !vk::RendererDrawUP(1, 1, sprite, sizeof(sprite), NoAttribute, NoAttribute,
                               0, NoAttribute, NoAttribute, 16) ||
           !Pixel(76, 80, Red) || !Pixel(84, 80, Green) || !Pixel(90, 80, Blue))
        {
            return false;
        }
        vk::RendererSetTextureOp(3, 0, 1);
        if(!Draw(8, 8, Red))
        {
            return false;
        }
        const auto quad = Quad(40, 8, Green);
        std::vector<Vertex> vertices;
        for(unsigned int i = 0; i < 1600; ++i)
        {
            vertices.insert(vertices.end(), quad.begin(), quad.end());
        }
        return vk::RendererDrawUP(4, static_cast<unsigned int>(vertices.size() / 3),
                                  vertices.data(), sizeof(Vertex), offsetof(Vertex, color),
                                  NoAttribute, 0, NoAttribute) &&
               Pixel(16, 16, Red) && Pixel(48, 16, Green);
    }
    if(std::strcmp(scenario, "index") == 0)
    {
        // The two draws share geometry but have independent surface clips.
        // An ordinary draw immediately after them must cover the whole quad.
        const auto left = Quad(100, 8, Red);
        const auto right = Quad(100, 8, Green);
        const int a[] = { -5, 12, 108, 20 };
        const int b[] = { 108, 12, 900, 20 };
        const std::uint16_t all[] = { 0, 1, 2, 3, 4, 5 };
        if(!vk::RendererDrawUP(4, 2, left.data(), sizeof(Vertex), offsetof(Vertex, color),
                               NoAttribute, 0, NoAttribute, NoAttribute, NoAttribute, a) ||
           !vk::RendererDrawIndexed(4, 2, right.data(), 6, sizeof(Vertex), offsetof(Vertex, color),
                                    NoAttribute, all, 6, 0, 0, NoAttribute, NoAttribute, b) ||
           !Draw(128, 8, Green) || !Pixel(107, 12, Red) || !Pixel(108, 19, Green) ||
           !Pixel(107, 11, Blue) || !Pixel(108, 20, Blue) || !Pixel(132, 10, Green))
            return false;

        // The raw indexed path must deliver the lighting program's oD1.
        // Degenerate connectors between independent strips cannot fill the gap.
        const auto first = Quad(160, 8, Red);
        const auto second = Quad(200, 8, Green);
        const Vertex pair[] = { first[0], first[1], first[2], first[4],
                                second[0], second[1], second[2], second[4] };
        const std::uint16_t connected[] = { 0, 1, 2, 3, 3, 4, 4, 5, 6, 7 };
        if(!vk::RendererDrawIndexed(5, 8, pair, 8, sizeof(Vertex), offsetof(Vertex, color),
                                    NoAttribute, connected, 10, 0, 0, NoAttribute) ||
           !Pixel(168, 16, Red) || !Pixel(188, 16, Blue) || !Pixel(208, 16, Green))
            return false;

        auto lit = Quad(72, 8, Red);
        std::array<std::uint32_t, 60> shader{};
        shader[53] = 1;
        shader[8] = 5;
        shader[9] = 0x1500;
        vk::RendererSetPixelShader(shader.data());
        std::array<cxbx::d3d8::RawRasterVertex, 6> raw{};
        for(unsigned i = 0; i < lit.size(); ++i)
        {
            raw[i].X = lit[i].x;
            raw[i].Y = lit[i].y;
            raw[i].Rhw = 1;
            raw[i].Color = Red;
            raw[i].Secondary = 0x80123456;
        }
        using Raw = cxbx::d3d8::RawRasterVertex;
        const std::uint16_t order[] = { 0, 1, 2, 1, 4, 2 };
        if(!vk::RendererDrawIndexed(4, 2, raw.data(), raw.size(), sizeof(Raw),
                                    offsetof(Raw, Color), offsetof(Raw, Tex), order, 6, 0,
                                    4, offsetof(Raw, Fog), offsetof(Raw, Secondary)) ||
           !Pixel(80, 16, 0x80123456, true))
            return false;
        vk::RendererSetPixelShader(nullptr);
        const auto quad = Quad(40, 8, Green);
        std::vector<std::uint16_t> indices;
        for(unsigned int i = 0; i < 22000; ++i)
        {
            for(std::uint16_t index = 0; index < 6; ++index)
            {
                indices.push_back(index);
            }
        }
        return Draw(8, 8, Red) &&
               vk::RendererDrawIndexed(4, static_cast<unsigned int>(indices.size() / 3),
                                       quad.data(), 6, sizeof(Vertex), offsetof(Vertex, color),
                                       NoAttribute, indices.data(), static_cast<unsigned int>(indices.size()), 0, 0, NoAttribute) &&
               Pixel(16, 16, Red) && Pixel(48, 16, Green);
    }
    if(std::strcmp(scenario, "backbuffer") == 0)
    {
        // Copy both halves through a smaller target, then sample it with
        // normalized coordinates. A stale snapshot swaps the second pass.
        int key = 0;
        constexpr float halfHeight = Height * 0.5f;
        for(const auto top : { Red, Green })
        {
            const auto bottom = top == Red ? Green : Red;
            vk::RendererSetTexture(0, nullptr, nullptr, 0, 0, 0, 0);
            if(!Draw(8, 8, top) || !Draw(8, halfHeight + 8, bottom))
                return false;
            vk::RendererSetRenderTarget(&key, 64, 64, nullptr, &key);
            vk::RendererSetViewport({ .width = 64, .height = 64 });
            vk::RendererClear(1, Blue, 1, 0);
            if(!vk::RendererSetBackbufferTexture(0, false))
                return false;
            for(const auto row : { 0u, 1u })
            {
                auto quad = Quad(0, static_cast<float>(32 * row), 0xFFFFFFFFu);
                for(auto& vertex : quad)
                {
                    vertex.u = 16.5f;
                    vertex.v = 16.5f + static_cast<float>(row) * halfHeight;
                }
                if(!vk::RendererDrawUP(4, 2, quad.data(), sizeof(Vertex), offsetof(Vertex, color),
                                       offsetof(Vertex, u), 0, NoAttribute))
                    return false;
            }
            vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
            vk::RendererSetViewport({ .width = Width, .height = Height });
            const float x = top == Red ? 40.0f : 72.0f;
            if(!vk::RendererSetStageRenderTargetTexture(0, &key) || !Draw(x, 8, 0xFFFFFFFFu))
                return false;
        }
        // Delay the first readback until both captures have been recorded.
        if(!Pixel(42, 10, Red) || !Pixel(42, 18, Green) || !Pixel(50, 10, Blue) ||
           !Pixel(74, 10, Green) || !Pixel(74, 18, Red))
            return false;
        // A snapshot must survive a clear of its source before sampling.
        if(!vk::RendererSetBackbufferTexture(0, true))
            return false;
        vk::RendererClear(1, Blue, 1, 0);
        auto quad = Quad(8, 8, 0xFFFFFFFFu);
        for(auto& vertex : quad)
        {
            vertex.u = 16.5f;
            vertex.v = 16.5f;
        }
        return vk::RendererDrawUP(4, 2, quad.data(), sizeof(Vertex), offsetof(Vertex, color),
                                  offsetof(Vertex, u), 0, NoAttribute) &&
               Pixel(16, 16, Green, true) && Pixel(16, Height / 2 + 16, Blue);
    }
    if(std::strcmp(scenario, "target") == 0)
    {
        if(!Draw(8, 8, Red))
        {
            return false;
        }
        int key = 0;
        const auto first = vk::RendererInsertFence();
        if(!first || !vk::RendererWaitFence(first) || vk::RendererFencePending(first) ||
           !Pixel(16, 16, Red) || !Draw(80, 8, Green))
        {
            return false;
        }
        const auto second = vk::RendererInsertFence();
        if(!second || second == first || vk::RendererFencePending(first) ||
           !vk::RendererWaitIdle() || vk::RendererBusy() || !Pixel(88, 16, Green))
        {
            return false;
        }
        // Alternate targets while the last submission may still be pending.
        // On sampled frames check the active offscreen target after waiting.
        int targets[2]{};
        std::vector<std::uint32_t> sample(Width * Height);
        auto previous = second;
        for(unsigned int i = 0; i < 128; ++i)
        {
            auto* target = &targets[i % 2];
            vk::RendererSetRenderTarget(target, Width, Height, nullptr, target);
            vk::RendererSetViewport({ .width = Width, .height = Height });
            const auto color = i % 2 ? Green : Red;
            vk::RendererClear(1, Blue, 1, 0);
            if(!Draw(8, 8, color))
                return false;
            const auto fence = vk::RendererInsertFence();
            if(!fence || fence == previous || vk::RendererFencePending(previous) ||
               !vk::RendererWaitFence(previous))
                return false;
            if((i % 7 == 0 || i == 127) &&
               (!vk::RendererWaitFence(fence) || vk::RendererFencePending(fence) ||
                !vk::RendererReadTarget(sample.data(), Width * 4) ||
                sample[16 * Width + 16] != color || sample[80 * Width + 80] != Blue))
                return false;
            previous = fence;
        }
        // Exercise the lower half of a vertically supersampled target.
        vk::RendererSetRenderTarget(&key, Width, Height * 2, nullptr, &key);
        vk::RendererSetViewport({ .width = Width, .height = Height * 2 });
        vk::RendererClear(1, Green, 1, 0);
        std::vector<std::uint32_t> read(Width * Height * 2);
        if(!Draw(8, Height + 8, Red) ||
           !vk::RendererReadTarget(read.data(), Width * 4) ||
           read[(Height + 16) * Width + 16] != Red || read.back() != Green)
        {
            return false;
        }
        // A clipped supersampled scene can be shorter than twice the
        // display height. Both opaque draws must survive the readback.
        constexpr unsigned clippedHeight = 825;
        if(!vk::RendererSetRenderTarget(&key, Width, clippedHeight, nullptr, &key))
        {
            return false;
        }
        vk::RendererSetViewport({ .width = Width, .height = clippedHeight });
        vk::RendererClear(1, Green, 1, 0);
        BindTintShader();
        const float white[] = { 1, 1, 1, 1 };
        vk::RendererSetPixelShaderConstant(7, white);
        constexpr unsigned row = (clippedHeight - 8) * Width;
        if(!Draw(8, clippedHeight - 16, Red) || !Draw(24, clippedHeight - 16, Blue) ||
           !vk::RendererReadTarget(read.data(), Width * 4) ||
           read[row + 16] != Red || read[row + 32] != Blue || read[row + 48] != Green)
        {
            return false;
        }
        // Reuse the key for a 2x2 supersampled scene. Exercise both the
        // far quadrant and the last pixel of the readback staging buffer.
        vk::RendererSetRenderTarget(&key, Width * 2, Height * 2, nullptr, &key);
        vk::RendererSetViewport({ .width = Width * 2, .height = Height * 2 });
        vk::RendererClear(1, Green, 1, 0);
        read.resize(Width * Height * 4);
        BindTintShader();
        vk::RendererSetRasterState(27, 1);
        vk::RendererSetRasterState(19, 5);
        vk::RendererSetRasterState(20, 6);
        const float red[] = { 1, 0, 0, 1 };
        const float blue[] = { 0, 0, 1, 1 };
        vk::RendererSetPixelShaderConstant(7, red);
        if(!Draw(Width + 8, Height + 8, 0xFFFFFFFFu))
        {
            return false;
        }
        vk::RendererSetPixelShaderConstant(7, blue);
        if(!Draw(8, 8, 0xFFFFFFFFu) ||
           // Repeated translucent draws share identical combiner state.
           !Draw(40, 8, 0x80FFFFFFu) || !Draw(40, 8, 0x80FFFFFFu) ||
           vk::RendererReadTarget(read.data(), Width * 8 - 1) ||
           !vk::RendererReadTarget(read.data(), Width * 8) ||
           read[(Height + 16) * Width * 2 + Width + 16] != Red ||
           read[16 * Width * 2 + 16] != Blue || read.back() != Green ||
           (read[16 * Width * 2 + 48] & 0xFFFFFF) != 0x003FC0)
        {
            return false;
        }
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        return Pixel(16, 16, Red) && Pixel(100, 100, Blue);
    }
    if(std::strcmp(scenario, "target_write") == 0)
    {
        // CPU rows uploaded into a keyed target, read back, then drawn over;
        // refused for an unknown key or an oversized extent; and the same
        // for the main target.
        int key = 0;
        vk::RendererSetRenderTarget(&key, 64, 32, nullptr, &key);
        std::vector<std::uint32_t> rows(64 * 32);
        for(unsigned int y = 0; y < 32; ++y)
        {
            for(unsigned int x = 0; x < 64; ++x)
            {
                rows[y * 64 + x] = x < 32 ? Red : Green;
            }
        }
        if(!vk::RendererWriteTargetPixels(&key, rows.data(), 64 * 4, 64, 32))
        {
            return false;
        }
        std::vector<std::uint32_t> read(64 * 32, 0);
        if(!vk::RendererReadTargetPixels(&key, read.data(), 64 * 4, 64, 32) ||
           read != rows)
        {
            std::fprintf(stderr, "keyed target upload did not read back\n");
            return false;
        }
        if(!Draw(0, 0, Blue))
        {
            return false;
        }
        if(!vk::RendererReadTargetPixels(&key, read.data(), 64 * 4, 64, 32) ||
           read[0] != Blue || (read[20 * 64 + 20] & 0xFFFFFF) != (Red & 0xFFFFFF) ||
           (read[31 * 64 + 63] & 0xFFFFFF) != (Green & 0xFFFFFF))
        {
            std::fprintf(stderr, "a draw over an uploaded target lost the upload\n");
            return false;
        }
        // A second read without intervening draws can reuse the staging
        // contents. Preserve padding in every destination row.
        std::vector<std::uint32_t> padded(67 * 32, 0xDEADBEEFu);
        if(!vk::RendererReadTargetPixels(&key, padded.data(), 67 * 4, 64, 32))
        {
            return false;
        }
        for(unsigned int y = 0; y < 32; ++y)
        {
            for(unsigned int x = 0; x < 67; ++x)
            {
                if(padded[y * 67 + x] != (x < 64 ? read[y * 64 + x] : 0xDEADBEEFu))
                {
                    return false;
                }
            }
        }
        // A partial copy has a different row stride in staging. Rebinding
        // the full extent must fetch all its rows again.
        if(!vk::RendererReadTargetPixels(&key, padded.data(), 67 * 4, 8, 8) ||
           !vk::RendererReadTargetPixels(&key, padded.data(), 67 * 4, 64, 32) ||
           padded[31 * 67 + 63] != Green)
        {
            return false;
        }
        // CPU uploads do not open a draw batch but invalidate cached pixels.
        rows[0] = Green;
        if(!vk::RendererWriteTargetPixels(&key, rows.data(), 64 * 4, 64, 32) ||
           !vk::RendererReadTargetPixels(&key, read.data(), 64 * 4, 64, 32) || read != rows)
        {
            return false;
        }
        int missing = 0;
        if(vk::RendererWriteTargetPixels(&missing, rows.data(), 64 * 4, 64, 32) ||
           vk::RendererWriteTargetPixels(&key, rows.data(), 64 * 4, 64, 33))
        {
            std::fprintf(stderr, "an unreachable or oversized target write succeeded\n");
            return false;
        }
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        std::vector<std::uint32_t> frame(Width * Height, Red);
        if(!vk::RendererWriteTargetPixels(nullptr, frame.data(), Width * 4, Width, Height) ||
           !Pixel(600, 400, Red))
        {
            std::fprintf(stderr, "main target upload did not read back\n");
            return false;
        }
        return Draw(8, 8, Green) && Pixel(16, 16, Green) && Pixel(400, 400, Red);
    }
    if(std::strcmp(scenario, "combiner") == 0)
    {
        BindTintShader();
        for(unsigned int i = 0; i < 40; ++i)
        {
            const float color[4] = { static_cast<float>(i * 6) / 255.0f,
                                     static_cast<float>(255 - i * 6) / 255.0f, 0, 1 };
            vk::RendererSetPixelShaderConstant(7, color);
            if(!Draw(static_cast<float>((i % 20) * 24), static_cast<float>((i / 20) * 24), 0xFFFFFFFFu))
            {
                return false;
            }
        }
        // No readback/submit until every differently colored draw is recorded.
        for(unsigned int i = 0; i < 40; ++i)
        {
            if(!Pixel((i % 20) * 24 + 8, (i / 20) * 24 + 8, (i * 6 << 16) | ((255 - i * 6) << 8)))
            {
                return false;
            }
        }
        // Submission and a disable/re-enable must preserve the current shader.
        vk::RendererSetPixelShader(nullptr);
        BindTintShader();
        if(!Draw(8, 80, 0xFFFFFFFFu) || !Pixel(16, 88, 0xEA1500u))
        {
            return false;
        }
        // RGB-only walls must occlude the brighter layer behind them.
        // Keep all three draws in the same submission before reading back.
        const float white[] = { 1, 1, 1, 1 };
        vk::RendererSetPixelShaderConstant(7, white);
        vk::RendererSetDepthState(0, 1);
        vk::RendererSetDepthState(1, 1);
        vk::RendererSetDepthState(2, 4);
        vk::RendererSetRasterState(168, 7);
        if(!vk::RendererClear(3, 0x40102030u, 1, 0) ||
           !Draw(8, 8, Red, 0.9968f) || !Draw(24, 8, Green, 0.9968f))
        {
            return false;
        }
        vk::RendererSetRasterState(168, 15);
        if(!Draw(16, 8, Blue, 0.9970f) ||
           !Pixel(20, 16, 0x40FF0000u, true) || !Pixel(28, 16, 0x4000FF00u, true))
            return false;

        // Adjacent opaque NV2A strips need both color and depth preserved
        // within one submission. A later strip must stay behind both.
        const auto strip = [](float x, unsigned color, float z)
        {
            const auto quad = Quad(x, 8, color, z);
            constexpr std::uint16_t indices[] = { 0, 1, 2, 4 };
            constexpr int clip[] = { 0, 12, Width, 20 };
            return vk::RendererDrawIndexed(5, 2, quad.data(), quad.size(), sizeof(Vertex),
                                           offsetof(Vertex, color), NoAttribute, indices,
                                           4, 0, 0, NoAttribute, NoAttribute, clip);
        };
        vk::RendererSetRasterState(24, 64);
        vk::RendererSetRasterState(25, 5); // GREATER
        for(unsigned alphaTest : { 0u, 1u })
        {
            vk::RendererSetRasterState(15, alphaTest);
            if(!vk::RendererClear(3, 0xff102030u, 1, 0) ||
               !strip(8, Red, 0.9968f) || !strip(24, Green, 0.9968f) || !strip(16, Blue, 0.9970f) ||
               !Pixel(20, 12, Red) || !Pixel(28, 19, Green) ||
               !Pixel(20, 11, 0x102030u) || !Pixel(28, 20, 0x102030u))
                return false;
        }
        vk::RendererSetRasterState(15, 0);

        // Two read-only backdrop draws must preserve a nearer foreground
        // and each other's colour. Use the far plane itself so the same
        // coverage checks apply on adapters without optional depth clamp.
        vk::RendererSetRasterState(168, 15);
        vk::RendererSetDepthState(3, 1);
        if(!vk::RendererClear(3, 0xFF404040u, 1, 0) || !Draw(16, 8, Red, 0.5f))
            return false;
        vk::RendererSetDepthState(1, 0);
        if(!Draw(8, 8, Green, 1.0f) || !Draw(24, 8, Blue, 1.0f) ||
           !Pixel(12, 16, Green) || !Pixel(20, 16, Red) ||
           !Pixel(28, 16, Red) || !Pixel(36, 16, Blue))
            return false;
        // A later draw must still compare against the original depth.
        return Draw(8, 8, Green, 0.625f) && Draw(8, 8, Blue, 0.75f) &&
               Pixel(12, 16, Blue) && Pixel(20, 16, Red);
    }
    if(std::strcmp(scenario, "stencil") == 0)
    {
        // A projected shadow darkens the destination once, even where
        // several triangles of the same mesh overlap.
        vk::RendererClear(4, 0, 1, 0);
        vk::RendererSetRasterState(52, 1);
        vk::RendererSetRasterState(55, cxbx::d3d8::HostStencilOp(0x1E01)); // REPLACE
        vk::RendererSetRasterState(56, 6); // NOTEQUAL
        vk::RendererSetRasterState(57, 1);
        vk::RendererSetRasterState(27, 1);
        vk::RendererSetRasterState(19, 1);  // ZERO
        vk::RendererSetRasterState(20, 16); // CONSTANTALPHA
        vk::RendererSetRasterState(72, 0x90000000u);
        if(!Draw(8, 8, Red) || !Draw(16, 8, Red) ||
           !Pixel(12, 16, 0x90) || !Pixel(20, 16, 0x90))
        {
            return false;
        }
        vk::RendererSetRasterState(27, 0);
        const int rect[] = { 8, 8, 16, 24 };
        return vk::RendererClear(2, 0, 1, 0) && Draw(8, 8, Red) &&
               Pixel(12, 16, 0x90) && vk::RendererClear(4, 0, 1, 0, rect, 1) &&
               Draw(8, 8, Green) && Pixel(12, 16, Green) && Pixel(20, 16, 0x90) &&
               vk::RendererClear(4, 0, 1, 0) && vk::RendererEndFrameForPresent() &&
               Draw(8, 8, Red) && Pixel(20, 16, Red);
    }
    if(std::strcmp(scenario, "depth") == 0)
    {
        vk::RendererSetDepthState(0, 1);
        vk::RendererClear(2, 0, 0.25f, 0);
        if(!vk::RendererEndFrameForPresent())
        {
            return false;
        }
        return Draw(8, 8, Red) && Pixel(16, 16, Blue) &&
               vk::RendererClear(2, 0, 1.0f, 0) && Draw(8, 8, Green) && Pixel(16, 16, Green);
    }
    if(std::strcmp(scenario, "combiner_logic") == 0)
    {
        std::array<std::uint32_t, 60> shader = {};
        // Dashboard materials, including the independent texture alpha
        // masks and the final constant alpha of the three-stage draw.
        std::uint32_t base = 0x80402010, mask = 0x80104020;
        if(!vk::RendererSetTexture(0, &base, &base, 4, 1, 1, 21) ||
           !vk::RendererSetTexture(1, &mask, &mask, 4, 1, 1, 21))
            return false;
        shader[53] = 1;
        shader[54] = 1;
        shader[8] = 12;
        shader[9] = 0x1C80;
        shader[45] = shader[26] = 0xC00;
        shader[34] = 0x04200000;
        shader[0] = 0x14200000;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 80, 0x40ABCDEF) || !Pixel(16, 88, 0x40ABCDEF, true))
            return false;
        shader[34] = 0x08200000;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 80, 0x40ABCDEF) || !Pixel(16, 88, 0x40402010, true))
            return false;
        shader[34] = 0x04080000;
        shader[0] = 0x14180000;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 80, 0x8080FF00) || !Pixel(16, 88, 0x40202000, true, 1))
            return false;
        // Alternate specialized and interpreted draws with the same vertex
        // layout. An extra stage with no destinations leaves r0 unchanged.
        using Raw = cxbx::d3d8::RawRasterVertex;
        Raw raw[6]{};
        const auto quad = Quad(40, 80, 0x8080FF00);
        for(unsigned int i = 0; i < 6; ++i)
        {
            raw[i].X = quad[i].x;
            raw[i].Y = quad[i].y;
            raw[i].Rhw = 1.0f;
            raw[i].Color = quad[i].color;
            raw[i].Secondary = 0xFF400080;
            raw[i].Fog = 0.5f;
        }
        // A PASSTHRU stage provides BGRA straight from the interpolants.
        // Leave a different texture bound and use a non-unit Q.
        auto passthrough = shader;
        passthrough[54] = 0x81;
        passthrough[8] = 9;
        passthrough[9] = 0x1980;
        for(auto& vertex : raw)
        {
            vertex.Tex[1][0] = 0.125f;
            vertex.Tex[1][1] = 0.25f;
            vertex.Tex[1][2] = 0.5f;
            vertex.Tex[1][3] = 0.75f;
        }
        vk::RendererSetPixelShader(passthrough.data());
        if(!vk::RendererDrawUP(4, 2, raw, sizeof(Raw), offsetof(Raw, Color),
                               offsetof(Raw, Tex), 4, offsetof(Raw, Fog), offsetof(Raw, Secondary)) ||
           !Pixel(48, 88, 0xBF804020, true, 1))
            return false;
        for(auto& vertex : raw)
            std::fill_n(vertex.Tex[1], 4, 0.0f);
        vk::RendererSetFogColor(Green);
        vk::RendererSetFogState(1, 0, 0, 0x3F800000, 0x3F800000);
        const auto checkProgram = [](auto def, auto& vertices, std::uint32_t expected)
        {
            for(unsigned int i = 0; i < 2; ++i, ++def[53])
            {
                vk::RendererClear(1, Blue, 1, 0);
                vk::RendererSetPixelShader(def.data());
                if(!vk::RendererDrawUP(4, 2, vertices, sizeof(Raw), offsetof(Raw, Color),
                                       offsetof(Raw, Tex), 4, offsetof(Raw, Fog), offsetof(Raw, Secondary)) ||
                   !Pixel(48, 88, expected, true, 1))
                    return false;
            }
            return true;
        };
        auto program = shader;
        program[8] = 14;
        program[34] = 0x04200000;
        program[0] = 0x14200000;
        if(!checkProgram(program, raw, 0x8060FF40))
            return false;
        program[34] = 0x08040000;
        program[0] = 0x18140000;
        program[45] = program[26] = 0x10C00;
        if(!checkProgram(program, raw, 0x8140A040))
            return false;
        program[53] = 0x11102;
        program[8] = 0x130C0300;
        program[34] = 0xC4C8C5C8;
        program[0] = 0xD4D81010;
        program[1] = 0xDCD11010;
        program[26] = program[27] = 0xC0;
        program[11] = 0x80000000;
        if(!checkProgram(program, raw, 0x2030A008))
            return false;
        program[54] = 0x21;
        program[35] = 0xD8C920CC;
        program[46] = 0xC00;
        if(!checkProgram(program, raw, 0x2034B010))
            return false;
        vk::RendererSetFogState(0, 0, 0, 0x3F800000, 0x3F800000);
        shader[53] = 3;
        shader[54] = 0x21;
        shader[10] = 0x80000000;
        shader[34] = 0x08200000;
        shader[35] = 0x0C202009;
        shader[36] = 0x0C200000;
        shader[0] = 0x18200000;
        shader[1] = 0x1C190000;
        shader[2] = 0x1C110000;
        shader[46] = shader[47] = shader[27] = shader[28] = 0xC00;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 80, Red) || !Pixel(16, 88, 0x20506030, true, 1))
            return false;
        vk::RendererSetTexture(0, nullptr, nullptr, 0, 0, 0, 0);
        vk::RendererSetTexture(1, nullptr, nullptr, 0, 0, 0, 0);
        shader = {};
        // Final RGB takes D, final alpha takes G, independently of count flags.
        shader[53] = 1;
        shader[8] = 4;
        shader[9] = 0x00001400;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 8, 0x80402010u) || !Pixel(16, 16, 0x80402010u, true))
        {
            return false;
        }
        // A half-biased input must subtract one half, not scale the input.
        shader = {};
        shader[53] = 1;
        shader[10] = 0xFFFFFFFFu;
        shader[34] = 0x81200000;
        shader[45] = 0x000000C0;
        vk::RendererSetPixelShader(shader.data());
        // Halfway UNORM rounding can differ by one across drivers.
        if(!Draw(40, 8, 0xFFFFFFFFu) || !Pixel(48, 16, 0x808080u, false, 1))
        {
            return false;
        }
        // Output scaling applies to the separate AB result too.
        shader[34] = 0x04200000;
        shader[45] = 0x000100C0;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(72, 8, 0xFF204060u) || !Pixel(80, 16, 0x4080C0u))
        {
            return false;
        }
        // Without UNIQUE_C0, the second stage still reads constant zero.
        shader = {};
        shader[53] = 2;
        shader[10] = Red;
        shader[11] = Green;
        shader[35] = 0x01200000;
        shader[46] = 0x000000C0;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(104, 8, 0xFFFFFFFFu) || !Pixel(112, 16, Red))
        {
            return false;
        }
        shader[53] |= 0x1000;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(136, 8, 0xFFFFFFFFu) || !Pixel(144, 16, Green))
        {
            return false;
        }
        // RGB writes r0 while alpha reads its OLD blue component.
        shader = {};
        shader[53] = 2;
        shader[10] = Red;
        shader[34] = 0x04200000;
        shader[45] = 0xC0;
        shader[35] = 0x01200000;
        shader[46] = 0xC0;
        shader[1] = 0x0C200000;
        shader[27] = 0xC0;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(168, 8, 0xFF000040u) || !Pixel(176, 16, 0x40FF0000u, true))
        {
            return false;
        }
        // Runtime c0 is a valid mapping, including an explicit zero update.
        shader = {};
        shader[53] = 1;
        shader[8] = 1;
        shader[43] = Red;
        const float zero[4] = {};
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetPixelShaderConstant(0, zero);
        return Draw(200, 8, 0xFFFFFFFFu) && Pixel(208, 16, 0);
    }
    if(std::strcmp(scenario, "bump") == 0)
    {
        // BUMPENVMAP displacement through the PS texture modes: a 1x1 bump
        // source (du = dv = 1, B = 0) shifts a 2x1 stage sample by the
        // stage's matrix; BUMPENVMAP_LUM then scales the sample by
        // B*lScale + lOffset (texbem/texbeml). The check pixel sits at
        // u = 0.28125, so M00 = 0.5 moves it from the red to the green
        // texel under any address or filter mode.
        int bumpKey = 0;
        int sampleKey = 1;
        const std::uint32_t bumpTexel = 0xFFFFFF00u; // R=255 G=255 B=0
        const std::uint32_t sampleTexels[2] = { Red, Green };
        if(!vk::RendererSetTexture(0, &bumpKey, &bumpTexel, 4, 1, 1, 21) ||
           !vk::RendererSetTexture(1, &sampleKey, sampleTexels, 8, 2, 1, 21))
        {
            return false;
        }
        // r0.rgb = t1 (A = t1, B = ONE); both stages sample plain first.
        std::array<std::uint32_t, 60> shader = {};
        shader[53] = 1;
        shader[34] = 0x09200000u;
        shader[45] = 0x00000C00u;
        shader[54] = 0x21u; // stage 0/1 = PROJECT2D
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 8, 0xFFFFFFFFu) || !Pixel(12, 16, Red))
        {
            return false;
        }
        // Stage 1 in BUMPENVMAP mode with MAT00 = 0.5: the matrices are
        // device state and survive the new shader revision.
        shader[54] = 0xC1u; // stage 1 = BUMPENVMAP
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetBumpEnvState(1, 0, 0x3F000000u); // MAT00 = 0.5f
        if(!Draw(40, 8, 0xFFFFFFFFu) || !Pixel(44, 16, Green))
        {
            return false;
        }
        // BUMPENVMAP_LUM scales the sampled texel; the bump texel's B is
        // zero, so the 0.5 offset halves the green channel.
        shader[54] = 0xE1u; // stage 1 = BUMPENVMAP_LUM
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetBumpEnvState(1, 4, 0x3F800000u); // LSCALE = 1.0f
        vk::RendererSetBumpEnvState(1, 5, 0x3F000000u); // LOFFSET = 0.5f
        if(!Draw(72, 8, 0xFFFFFFFFu) || !Pixel(76, 16, 0x008000u, false, 1))
        {
            return false;
        }
        // Stage 2 bump with the PSInputTexture-selected source 0: the same
        // displacement through stage 2's own matrix and texture.
        if(!vk::RendererSetTexture(2, &sampleKey, sampleTexels, 8, 2, 1, 21))
        {
            return false;
        }
        shader[34] = 0x0A200000u; // r0.rgb = t2
        shader[54] = 0x1821u;     // stage 2 = BUMPENVMAP
        shader[56] = 0u;          // stage 2 source = t0
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetBumpEnvState(2, 0, 0x3F000000u);
        if(!Draw(104, 8, 0xFFFFFFFFu) || !Pixel(108, 16, Green))
        {
            return false;
        }
        // A fixed-function draw after a bump shader samples every stage
        // plain: clearing the pixel shader must not leave stage 1 scaling its
        // texel by the stale BUMPENVMAP_LUM terms (0 * 1.0 + 0.5 here).
        shader[34] = 0x09200000u; // r0.rgb = t1
        shader[54] = 0xE1u;       // stage 1 = BUMPENVMAP_LUM
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetPixelShader(nullptr);
        int whiteKey = 3;
        const std::uint32_t whiteTexel = 0xFFFFFFFFu;
        if(!vk::RendererSetTexture(1, &whiteKey, &whiteTexel, 4, 1, 1, 21))
        {
            return false;
        }
        vk::RendererSetTextureOp(0, 0, 2); // SELECTARG1 (texture)
        vk::RendererSetTextureOp(1, 0, 2);
        vk::RendererSetTextureOp(0, 3, 2);
        vk::RendererSetTextureOp(1, 3, 2);
        if(!Draw(136, 8, 0xFFFFFFFFu) || !Pixel(140, 16, 0xFFFFFFFFu))
        {
            return false;
        }

        // Dependent reads replace both coordinates. GB selects the top right
        // texel and AR selects the bottom left, independent of the quad UVs.
        int sourceKey = 4;
        int lookupKey = 5;
        const std::uint32_t source = 0x40BFBF40u;
        const std::uint32_t lookup[] = { Red, Green, Blue, Red };
        if(!vk::RendererSetTexture(0, &sourceKey, &source, 4, 1, 1, 21) ||
           !vk::RendererSetTexture(1, &lookupKey, lookup, 8, 2, 2, 21))
        {
            return false;
        }
        shader[54] = 0x201u; // stage 1 = DPNDNT_GB
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(8, 40, 0xFFFFFFFFu) || !Pixel(12, 44, Green, false, 1))
        {
            return false;
        }
        shader[54] = 0x1E1u; // stage 1 = DPNDNT_AR
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(40, 40, 0xFFFFFFFFu) || !Pixel(44, 44, Blue, false, 1))
        {
            return false;
        }
        // Stage 2 must honor PSInputTexture. Using t0's AR would give red.
        if(!vk::RendererSetTexture(0, &bumpKey, &bumpTexel, 4, 1, 1, 21) ||
           !vk::RendererSetTexture(1, &sourceKey, &source, 4, 1, 1, 21) ||
           !vk::RendererSetTexture(2, &lookupKey, lookup, 8, 2, 2, 21))
        {
            return false;
        }
        shader[34] = 0x0A200000u; // r0.rgb = t2
        shader[54] = 0x3C21u;     // stage 2 = DPNDNT_AR
        shader[56] = 1u << 16u;   // stage 2 source = t1
        vk::RendererSetPixelShader(shader.data());
        return Draw(72, 40, 0xFFFFFFFFu) && Pixel(76, 44, Blue, false, 1);
    }
    if(std::strcmp(scenario, "fog") == 0)
    {
        // Post-combiner fog blend: the per-vertex o[FOG] value rides a
        // trailing float. Mode NONE passes the factor through clamped
        // (1 = shade, 0 = fog color); LINEAR runs the table lookup over the
        // view-space coordinate with the FOGSTART/FOGEND parameters.
        struct FogVertex
        {
            float x, y, z, rhw;
            std::uint32_t color;
            float u, v;
            float fog;
        };
        const auto fogQuad = [&](float ox, float oy, float fogValue) {
            const FogVertex verts[6] = {
                { ox, oy, 0.5f, 1, Red, 0, 0, fogValue },
                { ox + 16, oy, 0.5f, 1, Red, 1, 0, fogValue },
                { ox, oy + 16, 0.5f, 1, Red, 0, 1, fogValue },
                { ox + 16, oy, 0.5f, 1, Red, 1, 0, fogValue },
                { ox + 16, oy + 16, 0.5f, 1, Red, 1, 1, fogValue },
                { ox, oy + 16, 0.5f, 1, Red, 0, 1, fogValue },
            };
            return vk::RendererDrawUP(4, 2, verts, sizeof(FogVertex),
                                      offsetof(FogVertex, color),
                                      offsetof(FogVertex, u), 0,
                                      offsetof(FogVertex, fog));
        };
        const std::uint32_t green = 0xFF00FF00u; // fog color (0,255,0)
        vk::RendererSetFogColor(green);
        // Mode NONE: the shader-written factor blends directly.
        vk::RendererSetFogState(1, 0, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        if(!fogQuad(8, 8, 1.0f) || !Pixel(16, 16, Red) ||
           !fogQuad(40, 8, 0.0f) || !Pixel(48, 16, Green & 0xFFFFFFu) ||
           !fogQuad(72, 8, 0.5f) || !Pixel(76, 16, 0x808000u, false, 1))
        {
            return false;
        }
        // Mode LINEAR: factor = (end - v) / (end - start); v = 0.25 over
        // [0,1] gives 0.75 shade + 0.25 fog.
        vk::RendererSetFogState(1, 3, 0u, 0x3F800000u, 0x3F800000u);
        if(!fogQuad(104, 8, 0.25f) || !Pixel(108, 16, 0xBF4000u, false, 1))
        {
            return false;
        }
        // Disabling fog leaves the raw shade even with a fogged vertex.
        vk::RendererSetFogState(0, 0, 0u, 0x3F800000u, 0x3F800000u);
        if(!fogQuad(136, 8, 0.0f) || !Pixel(140, 16, Red))
        {
            return false;
        }
        // FOG.a * diffuse + (1 - FOG.a) * FOG.rgb. Without a fog
        // coordinate the combiner should retain the diffuse color.
        std::array<std::uint32_t, 60> shader = {};
        shader[53] = 1;
        shader[8] = 0x13040300;
        shader[9] = 0x00001400;
        vk::RendererSetPixelShader(shader.data());
        if(!Draw(168, 8, Red) || !Pixel(176, 16, Red) ||
           !fogQuad(200, 8, 0.5f) || !Pixel(208, 16, 0x808000u, false, 1))
        {
            return false;
        }
        // Raw NV2A: FOG.a * C0 + (1 - FOG.a) * R0, with R0 = primary
        // and C0 black. An explicit zero factor must still pass through.
        using Raw = cxbx::d3d8::RawRasterVertex;
        Raw raw[6]{};
        const auto quad = Quad(264, 8, Red);
        for(unsigned i = 0; i < 6; ++i)
        {
            raw[i].X = quad[i].x;
            raw[i].Y = quad[i].y;
            raw[i].Rhw = 1.0f;
            raw[i].Color = Red;
            raw[i].Secondary = Green;
        }
        std::array<std::uint32_t, 60> program{};
        program[53] = 1;
        program[34] = 0x04200000;
        program[45] = 0xC0;
        program[8] = 0x13010C00;
        program[9] = 0x00001400;
        const auto drawRaw = [&]()
        {
            vk::RendererSetPixelShader(program.data());
            return vk::RendererDrawUP(4, 2, raw, sizeof(Raw), offsetof(Raw, Color), offsetof(Raw, Tex),
                                      4, offsetof(Raw, Fog), offsetof(Raw, Secondary));
        };
        if(!drawRaw() || !Pixel(272, 16, Red))
        {
            return false;
        }
        program[34] = 0x05200000;
        if(!drawRaw() || !Pixel(272, 16, Green))
        {
            return false;
        }
        // Fixed-function geometry uses FOG.a to mix R0 with FOG.rgb.
        program[34] = 0x04200000;
        program[8] = 0x130C0300;
        cxbx::nv2a::PgraphRenderState render{};
        const auto fixedFog = [&]()
        {
            for(auto& vertex : raw)
                vertex.Fog = cxbx::nv2a::DistanceFogFactor(render, 2.0f);
            return drawRaw();
        };
        if(!fixedFog() || !Pixel(272, 16, Red))
            return false;
        render.fogEnable = true;
        render.fogMode = 0x2601;
        render.fogGenMode = 1;
        render.fogBias = 2.0f;
        render.fogScale = -0.25f;
        if(!fixedFog() || !Pixel(272, 16, 0x808000u, false, 1))
            return false;
        vk::RendererSetPixelShader(shader.data());
        // An explicit final combiner owns the blend even with fog enabled.
        vk::RendererSetFogState(1, 0, 0u, 0x3F800000u, 0x3F800000u);
        return fogQuad(232, 8, 0.5f) && Pixel(240, 16, 0x808000u, false, 1);
    }
    if(std::strcmp(scenario, "cube") == 0)
    {
        // Cube-map mirroring: six solid faces uploaded face-major, sampled
        // by direction through the vec3 texcoord layout. D3D8 face order:
        // +X, -X, +Y, -Y, +Z, -Z.
        struct CubeVertex
        {
            float x, y, z, rhw;
            std::uint32_t color;
            float dirX, dirY, dirZ;
        };
        constexpr unsigned int kCubeSize = 64;
        std::vector<std::uint32_t> faces(
            static_cast<std::size_t>(kCubeSize) * kCubeSize * 6);
        for(std::size_t i = 0; i < faces.size(); ++i)
        {
            faces[i] = Blue;
        }
        const auto fillFace = [&](unsigned int face, std::uint32_t color) {
            const std::size_t begin =
                static_cast<std::size_t>(face) * kCubeSize * kCubeSize;
            std::fill(faces.begin() + static_cast<std::ptrdiff_t>(begin),
                      faces.begin() + static_cast<std::ptrdiff_t>(
                                          begin + kCubeSize * kCubeSize),
                      color);
        };
        fillFace(0, Red);    // +X
        fillFace(4, Green);  // +Z
        fillFace(5, 0xFFFFFF00u); // -Z (yellow)

        int cubeKey = 0;
        const auto cubeQuad = [&](float x, float y, float dx, float dy,
                                  float dz) {
            const CubeVertex verts[6] = {
                { x, y, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
                { x + 16, y, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
                { x, y + 16, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
                { x + 16, y, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
                { x + 16, y + 16, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
                { x, y + 16, 0.5f, 1, 0xFFFFFFFFu, dx, dy, dz },
            };
            return vk::RendererDrawUP(4, 2, verts, sizeof(CubeVertex),
                                      offsetof(CubeVertex, color),
                                      offsetof(CubeVertex, dirX), 3,
                                      NoAttribute);
        };
        if(!vk::RendererSetCubeTexture(0, &cubeKey, faces.data(),
                                       kCubeSize * 4, kCubeSize, 21) ||
           !cubeQuad(8, 8, 0.0f, 0.0f, 1.0f) ||   // +Z -> green
           !cubeQuad(40, 8, 1.0f, 0.0f, 0.0f) ||  // +X -> red
           !cubeQuad(72, 8, 0.0f, 0.0f, -1.0f) || // -Z -> yellow
           !Pixel(16, 16, Green) || !Pixel(48, 16, Red) ||
           !Pixel(80, 16, 0xFFFF00u))
        {
            return false;
        }
        // Rebinding a 2D texture on the stage must restore 2D sampling.
        if(!vk::RendererSetTexture(0, &cubeKey, &Red, 4, 1, 1, 21) ||
           !cubeQuad(8, 40, 0.0f, 0.0f, 1.0f) || !Pixel(16, 48, Red))
        {
            return false;
        }
        // And back to the cube: the cached entry must survive the 2D bind.
        if(!(vk::RendererSetCubeTexture(0, &cubeKey, faces.data(),
                                        kCubeSize * 4, kCubeSize, 21) &&
             cubeQuad(40, 40, 0.0f, 0.0f, 1.0f) && Pixel(48, 48, Green)))
        {
            return false;
        }
        // DXT1 cube: 4x4 faces = one solid block per face (color0 expands
        // everywhere). +Z block decodes green, -Z yellow.
        constexpr unsigned int kDxtSize = 4;
        std::vector<std::uint8_t> dxtFaces(8 * 6, 0);
        const auto dxtBlock = [](std::uint16_t rgb565,
                                 std::uint8_t out[8]) {
            // One 8-byte DXT1 block: color0, color1, four all-zero selector
            // bytes -- every texel takes color0.
            out[0] = static_cast<std::uint8_t>(rgb565 & 0xFF);
            out[1] = static_cast<std::uint8_t>(rgb565 >> 8);
            out[2] = out[3] = out[4] = out[5] = out[6] = out[7] = 0;
        };
        const auto green565 = 0x07E0; // 0 111111 00000 -> (0,255,0)
        const auto yellow565 = 0xFFE0; // 11111 111111 00000 -> (255,255,0)
        dxtBlock(green565, dxtFaces.data() + 4 * 8);
        dxtBlock(yellow565, dxtFaces.data() + 5 * 8);
        return vk::RendererSetCubeTexture(0, &cubeKey, dxtFaces.data(), 8,
                                          kDxtSize, 0x31545844u /*'DXT1'*/) &&
               cubeQuad(8, 72, 0.0f, 0.0f, 1.0f) &&
               cubeQuad(40, 72, 0.0f, 0.0f, -1.0f) &&
               Pixel(16, 80, Green) && Pixel(48, 80, 0xFFFF00u);
    }
    if(std::strcmp(scenario, "shadow") == 0)
    {
        // Shadow-map sampling: the RT's depth image (cleared to 0.5) is
        // bound by its depth key; LESSEQUAL compares depth <= r, so
        // r=0.7 lights and r=0.3 stays dark. Single-vec4 texcoord mode
        // (u, v, r, q).
        int rtKey = 0;
        int secondColor = 0;
        int depthKey = 0;
        vk::RendererSetRenderTarget(&rtKey, 64, 64, &depthKey, nullptr);
        vk::RendererClear(2, 0, 0.9f, 0);
        // A second colour pass updates the same depth surface. Rebinding
        // the first colour surface must not restore its old depth values.
        if(!vk::RendererSetRenderTarget(&secondColor, 64, 64, &depthKey, nullptr))
            return false;
        vk::RendererClear(2, 0, 0.5f, 0); // D3DCLEAR_ZBUFFER
        if(!vk::RendererSetRenderTarget(&rtKey, 64, 64, &depthKey, nullptr))
            return false;
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        vk::RendererSetShadowFunc(4); // D3DCMP_LESSEQUAL
        struct ShadowVertex
        {
            float x, y, z, rhw;
            std::uint32_t color;
            float u, v, r, q;
        };
        const auto shadowQuad = [&](float ox, float oy, float ref, float q = 1.0f,
                                    float extent = 1.0f) {
            const float edge = extent * q;
            const ShadowVertex verts[6] = {
                { ox, oy, 0.5f, 1, 0xFFFFFFFFu, 0, 0, ref, q },
                { ox + 16, oy, 0.5f, 1, 0xFFFFFFFFu, edge, 0, ref, q },
                { ox, oy + 16, 0.5f, 1, 0xFFFFFFFFu, 0, edge, ref, q },
                { ox + 16, oy, 0.5f, 1, 0xFFFFFFFFu, edge, 0, ref, q },
                { ox + 16, oy + 16, 0.5f, 1, 0xFFFFFFFFu, edge, edge, ref, q },
                { ox, oy + 16, 0.5f, 1, 0xFFFFFFFFu, 0, edge, ref, q },
            };
            return vk::RendererDrawUP(4, 2, verts, sizeof(ShadowVertex),
                                      offsetof(ShadowVertex, color),
                                      offsetof(ShadowVertex, u), 5,
                                      NoAttribute);
        };
        if(!vk::RendererSetDepthStageTexture(0, &depthKey) ||
           !shadowQuad(8, 8, 0.7f) ||   // 0.5 <= 0.7 -> lit
           !shadowQuad(40, 8, 0.3f) ||  // 0.5 <= 0.3 -> dark
           !Pixel(16, 16, 0xFFFFFFu) || !Pixel(48, 16, 0x000000u))
        {
            return false;
        }
        // Make the right half far depth. Projected D16 in texels and D24
        // in normalized UVs must both straddle the split with Q != 1.
        using cxbx::d3d8::ShadowDepth;
        const int right[] = { 32, 0, 64, 64 };
        if(!vk::RendererSetRenderTarget(&rtKey, 64, 64, &depthKey, nullptr) ||
           !vk::RendererClear(2, 0, 1.0f, 0, right, 1) ||
           !vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr))
        {
            return false;
        }
        vk::RendererSetShadowFunc(5); // GREATER
        if(!vk::RendererSetDepthStageTexture(0, &depthKey, { ShadowDepth::D16, true }) ||
           !vk::RendererStateBlockCapture(1) ||
           !shadowQuad(8, 72, 65512.0f * 2, 2, 64) ||
           !vk::RendererSetDepthStageTexture(0, &depthKey, { ShadowDepth::D24, false }) ||
           !shadowQuad(40, 72, 12582911.0f * 2, 2) ||
           !Pixel(12, 80, 0) || !Pixel(20, 80, 0xFFFFFFu) ||
           !Pixel(44, 80, 0) || !Pixel(52, 80, 0xFFFFFFu))
        {
            return false;
        }
        // Out-of-range references saturate at the guest format maximum.
        vk::RendererSetShadowFunc(3); // EQUAL
        if(!shadowQuad(8, 104, 16777216.0f) || !Pixel(20, 112, 0xFFFFFFu))
        {
            return false;
        }
        // An ordinary 2D bind must clear the shadow mode.
        int texKey = 0;
        if(!vk::RendererSetTexture(0, &texKey, &Green, 4, 1, 1, 21) ||
           !shadowQuad(8, 40, 0.7f) || !Pixel(16, 48, Green) ||
           !vk::RendererStateBlockApply(1))
        {
            return false;
        }
        vk::RendererStateBlockDelete(1);
        return shadowQuad(40, 104, 65512.0f * 2, 2, 64) &&
               Pixel(44, 112, 0) && Pixel(52, 112, 0xFFFFFFu);
    }
    if(std::strcmp(scenario, "volume") == 0)
    {
        // Volume-texture sampling: 4x4x4 slices of distinct colors,
        // sampled by texcoord xyz (slice 0 red, slice 3 blue).
        struct VolumeVertex
        {
            float x, y, z, rhw;
            std::uint32_t color;
            float u, v, w;
        };
        constexpr unsigned int kW = 4, kH = 4, kD = 4;
        std::vector<std::uint32_t> slices(
            static_cast<std::size_t>(kW) * kH * kD, Red);
        for(auto& texel : slices)
        {
            texel = Red;
        }
        const auto fillSlice = [&](unsigned int slice, std::uint32_t color) {
            const std::size_t begin =
                static_cast<std::size_t>(slice) * kW * kH;
            std::fill(slices.begin() + static_cast<std::ptrdiff_t>(begin),
                      slices.begin() + static_cast<std::ptrdiff_t>(
                                          begin + kW * kH),
                      color);
        };
        fillSlice(3, Blue);
        int volumeKey = 0;
        const auto volumeQuad = [&](float x, float y, float u, float v,
                                    float w) {
            const VolumeVertex verts[6] = {
                { x, y, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
                { x + 16, y, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
                { x, y + 16, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
                { x + 16, y, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
                { x + 16, y + 16, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
                { x, y + 16, 0.5f, 1, 0xFFFFFFFFu, u, v, w },
            };
            return vk::RendererDrawUP(4, 2, verts, sizeof(VolumeVertex),
                                      offsetof(VolumeVertex, color),
                                      offsetof(VolumeVertex, u), 3,
                                      NoAttribute);
        };
        if(!vk::RendererSetVolumeTexture(0, &volumeKey, slices.data(),
                                         kW * 4, kW, kH, kD, 21) ||
           !volumeQuad(8, 8, 0.5f, 0.5f, 0.125f) ||  // slice 0 -> red
           !volumeQuad(40, 8, 0.5f, 0.5f, 0.875f) || // slice 3 -> blue
           !Pixel(16, 16, Red) || !Pixel(48, 16, Blue))
        {
            return false;
        }
        // A 2D rebind must clear the volume mode.
        int texKey = 0;
        return vk::RendererSetTexture(0, &texKey, &Green, 4, 1, 1, 21) &&
               volumeQuad(8, 40, 0.5f, 0.5f, 0.125f) && Pixel(16, 48, Green);
    }
    if(std::strcmp(scenario, "sampling") == 0)
    {
        // Four texels per pixel. At a boundary the requested linear
        // minification filter must win over point magnification, even
        // without any smaller image levels.
        int mipKey = 0;
        std::array<unsigned, 64> stripes{};
        for(unsigned i = 0; i < stripes.size(); ++i)
            stripes[i] = i % 2 ? 0xFFFFFFFFu : 0xFF000000u;
        vk::RendererSetSamplerState(0, 2, 1);
        vk::RendererSetSamplerState(0, 3, 2);
        if(!vk::RendererSetTexture(0, &mipKey, stripes.data(), 256, 64, 1, 21) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, 0x808080, false, 1))
            return false;

        // A padded 2x2 mip between a red 4x4 base and a blue 1x1 tail.
        // Adjust bias, edit only the second row, then shorten the chain.
        std::array<unsigned, 16> base{};
        base.fill(Red);
        std::array<unsigned, 6> lower{ Green, Green, 0, Green, Green, 0 };
        const cxbx::d3d8::TextureMip mips[] = { { lower.data(), 12 }, { &Blue, 4 } };
        const auto bindMips = [&]()
        {
            return vk::RendererSetTexture(0, &mipKey, base.data(), 16, 4, 4, 21, nullptr, nullptr, false, 0, mips);
        };
        auto minified = Quad(8, 8, 0xFFFFFFFFu);
        for(auto& v : minified)
        {
            v.u *= 8;
            v.v = v.v * 8 + 0.25f; // y=16 and y=17 sample the two row centres
        }
        const auto drawMips = [&]()
        {
            return vk::RendererDrawUP(4, 2, minified.data(), sizeof(Vertex), offsetof(Vertex, color),
                                      offsetof(Vertex, u), 0, NoAttribute);
        };
        vk::RendererSetSamplerState(0, 5, 1);
        if(!bindMips() || !drawMips() || !Pixel(16, 16, Green))
            return false;
        vk::RendererSetSamplerState(0, 5, 2);
        vk::RendererSetSamplerState(0, 6, 0x3F000000); // +0.5
        if(!drawMips() || !Pixel(16, 16, 0x008080, false, 2) || !vk::RendererStateBlockCapture(17))
            return false;
        vk::RendererSetSamplerState(0, 6, 0x3F800000); // +1
        if(!drawMips() || !Pixel(16, 16, Blue) || !vk::RendererStateBlockApply(17) ||
           !drawMips() || !Pixel(16, 16, 0x008080, false, 2))
            return false;
        vk::RendererStateBlockDelete(17);
        vk::RendererSetSamplerState(0, 6, 0);
        vk::RendererSetSamplerState(0, 7, 2);
        if(!Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, Blue))
            return false;
        vk::RendererSetSamplerState(0, 7, 0);
        // A hardware LOD clamp can land between two guest levels.
        vk::RendererSetSamplerState(0, 9, 384);
        if(!drawMips() || !Pixel(16, 16, 0x008080, false, 2))
            return false;
        vk::RendererSetSamplerState(0, 9, 0);
        vk::RendererSetSamplerState(0, 10, 128);
        if(!drawMips() || !Pixel(16, 16, 0x808000, false, 2))
            return false;
        vk::RendererSetSamplerState(0, 10, 0xFFF);
        lower[3] = lower[4] = Red;
        if(!bindMips() || !drawMips() || !Pixel(16, 16, Green) || !Pixel(16, 17, Red))
            return false;
        if(!vk::RendererSetTexture(0, &mipKey, base.data(), 16, 4, 4, 21) ||
           !drawMips() || !Pixel(16, 16, Red))
            return false;
        vk::RendererSetSamplerState(0, 5, 0);
        vk::RendererSetSamplerState(0, 3, 1);
        vk::RendererReleaseTexture(&mipKey);

        int opaqueKey = 0;
        const std::uint16_t red = 0x7C00;
        if(!vk::RendererSetTexture(0, &opaqueKey, &red, 2, 1, 1, 24) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, 0xFFFF0000u, true))
        {
            return false;
        }
        int packedKey = 0;
        // A4R4G4B4 stores alpha in the most significant nibble.
        const std::uint16_t argb = 0x8E42;
        if(!vk::RendererSetTexture(0, &packedKey, &argb, 2, 1, 1, 26) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, 0x88EE4422u, true))
        {
            return false;
        }

        // D3DFMT_R5G6B5 keeps red in bits 15..11 and blue in bits 4..0.
        const std::uint16_t red565 = 0xF800;
        const std::uint16_t blue565 = 0x001F;
        if(!vk::RendererSetTexture(0, &packedKey, &red565, 2, 1, 1, 23) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, Red) ||
           !vk::RendererSetTexture(0, &packedKey, &blue565, 2, 1, 1, 23) ||
           !Draw(40, 8, 0xFFFFFFFFu) || !Pixel(48, 16, Blue))
        {
            return false;
        }

        // A linear RGB565 image uses texel units under both wrap and clamp.
        // At u=1.5 the second texel is sampled. A normalized repeat instead
        // lands on the third texel, even if the cached pixels are identical.
        std::array<std::uint16_t, 5> strip = { red565, 0x07E0, blue565, red565, red565 };
        const auto sampleStrip = [&](bool linear, std::uint32_t expected)
        {
            auto quad = Quad(72, 8, 0xFFFFFFFFu);
            for(auto& vertex : quad)
            {
                vertex.u = 1.5f;
                vertex.v = 0.5f;
            }
            return vk::RendererSetTexture(0, &packedKey, strip.data(), sizeof(strip), 5, 1, 23,
                                          nullptr, nullptr, linear) &&
                   vk::RendererDrawUP(4, 2, quad.data(), sizeof(Vertex), offsetof(Vertex, color),
                                      offsetof(Vertex, u), 0, NoAttribute) &&
                   Pixel(80, 16, expected);
        };
        vk::RendererSetSamplerState(0, 0, 1);
        if(!sampleStrip(true, Green) || !sampleStrip(false, Blue))
        {
            return false;
        }
        vk::RendererSetSamplerState(0, 0, 3);
        if(!sampleStrip(true, Green))
        {
            return false;
        }
        strip[1] = blue565;
        if(!sampleStrip(true, Blue))
        {
            return false;
        }
        vk::RendererSetSamplerState(0, 0, 1);

        // Reupload and resize a texture while earlier draws still reference
        // its previous contents. Each draw must retain its own sampled color.
        int textureKey = 0;
        const std::array<std::uint32_t, 4> greenPixels = { Green, Green, Green, Green };
        if(!vk::RendererSetTexture(0, &textureKey, &Red, 4, 1, 1, 21) ||
           !Draw(8, 40, 0xFFFFFFFFu) ||
           !vk::RendererSetTexture(0, &textureKey, &Blue, 4, 1, 1, 21) ||
           !Draw(40, 40, 0xFFFFFFFFu) ||
           !vk::RendererSetTexture(0, &textureKey, greenPixels.data(), 8, 2, 2, 21) ||
           !Draw(72, 40, 0xFFFFFFFFu) ||
           !Pixel(16, 48, Red) || !Pixel(48, 48, Blue) || !Pixel(80, 48, Green))
        {
            return false;
        }
        // A transient update can be superseded before a draw. Later draws
        // must see the latest bind, even after the caller reuses its memory.
        int transientKey = 0;
        auto transientColor = Blue;
        const auto bind = [&](const std::uint32_t& color)
        {
            return vk::RendererSetTexture(0, &transientKey, &color, 4, 1, 1, 21);
        };
        if(!bind(Red) || !bind(Blue) || !bind(Red) || !Draw(8, 72, 0xFFFFFFFFu) ||
           !bind(transientColor))
        {
            return false;
        }
        transientColor = Green;
        if(!Draw(40, 72, 0xFFFFFFFFu) || !bind(transientColor) || !bind(Red) ||
           !Draw(72, 72, 0xFFFFFFFFu) || !Pixel(16, 80, Red) ||
           !Pixel(48, 80, Blue) || !Pixel(80, 80, Red) || !bind(Blue))
        {
            return false;
        }
        vk::RendererReleaseTexture(&transientKey);
        if(!bind(Green) || !Draw(104, 72, 0xFFFFFFFFu) || !Pixel(112, 80, Green))
        {
            return false;
        }

        // A three-byte linear P8 level leaves its palette unaligned in
        // the snapshot. Later changes to either caller buffer must be safe.
        int paletteKey = 0;
        std::uint8_t indices[] = { 1, 1, 1 };
        std::array<unsigned long, 256> colors{};
        const auto bindPalette = [&]()
        {
            return vk::RendererSetTexture(0, &paletteKey, indices, 3, 3, 1, 41, colors.data());
        };
        colors[1] = Red;
        colors[2] = Green;
        if(!bindPalette() || !Draw(136, 72, 0xFFFFFFFFu))
            return false;
        colors[1] = Blue;
        if(!bindPalette())
            return false;
        colors[1] = Red;
        std::memset(indices, 2, sizeof(indices));
        if(!Draw(168, 72, 0xFFFFFFFFu) || !bindPalette() || !Draw(200, 72, 0xFFFFFFFFu))
            return false;
        std::memset(indices, 1, sizeof(indices));
        if(!bindPalette())
            return false;
        std::memset(indices, 2, sizeof(indices));
        if(!bindPalette() || !Draw(232, 72, 0xFFFFFFFFu) ||
           !Pixel(144, 80, Red) || !Pixel(176, 80, Blue) ||
           !Pixel(208, 80, Green) || !Pixel(240, 80, Green))
            return false;
        vk::RendererReleaseTexture(&paletteKey);

        // Cross both staging capacities with previously recorded draws.
        int largeKey = 0;
        std::vector<std::uint32_t> level(512 * 512, Red);
        for(unsigned i = 0; i < 50; ++i)
        {
            const unsigned row = i / 20;
            std::fill(level.begin(), level.end(), (i & 1u) ? Blue : Red);
            if(!vk::RendererSetTexture(0, &largeKey, level.data(), 2048, 512, 512, 21) ||
               !Draw(8.0f + static_cast<float>(i % 20) * 24.0f,
                     120.0f + static_cast<float>(row) * 24.0f, 0xFFFFFFFFu))
            {
                return false;
            }
        }
        if(!Pixel(16, 128, Red) || !Pixel(376, 128, Blue) || !Pixel(400, 128, Red) ||
           !Pixel(208, 176, Red) || !Pixel(232, 176, Blue))
        {
            return false;
        }
        // A projected lookup outside the texture must respect the guest
        // border, including when a state block restores a cached sampler.
        auto borderQuad = Quad(8, 80, 0xFFFFFFFFu);
        for(auto& vertex : borderQuad)
        {
            vertex.u = -2.0f;
            vertex.v = 0.5f;
        }
        const auto sampleBorder = [&](std::uint32_t expected)
        {
            return vk::RendererDrawUP(4, 2, borderQuad.data(), sizeof(Vertex),
                                      offsetof(Vertex, color), offsetof(Vertex, u),
                                      0, NoAttribute) &&
                   Pixel(16, 88, expected, true);
        };
        using cxbx::d3d8::TextureStateTarget;
        const cxbx::d3d8::TextureStageUpdate border[] = {
            { 0, 13, TextureStateTarget::Sampler, 0, 4 },
            { 0, 15, TextureStateTarget::Sampler, 4, 0xFFFFFFFFu },
        };
        vk::RendererApplyTextureStates(border);
        if(!sampleBorder(0xFFFFFFFFu) || !vk::RendererStateBlockCapture(1))
        {
            return false;
        }
        vk::RendererSetSamplerState(0, 4, 0xFF000000u);
        if(!sampleBorder(0xFF000000u))
        {
            return false;
        }
        vk::RendererSetSamplerState(0, 4, 0);
        if(!sampleBorder(0) || !vk::RendererStateBlockApply(1) || !sampleBorder(0xFFFFFFFFu))
        {
            return false;
        }
        vk::RendererSetSamplerState(0, 0, 1);
        vk::RendererSetSamplerState(0, 4, 0);
        // A 33-texel row spans two full comparison blocks and one tail
        // texel. Mutations in either region must refresh an existing image.
        std::array<std::uint32_t, 33> row;
        row.fill(Red);
        const auto sampleRow = [&](unsigned int texel, std::uint32_t expected)
        {
            auto quad = Quad(8, 120, 0xFFFFFFFFu);
            for(auto& vertex : quad)
            {
                vertex.u = (static_cast<float>(texel) + 0.5f) / 33.0f;
                vertex.v = 0.5f;
            }
            return vk::RendererSetTexture(0, &textureKey, row.data(), sizeof(row), 33, 1, 21) &&
                   vk::RendererDrawUP(4, 2, quad.data(), sizeof(Vertex), offsetof(Vertex, color),
                                      offsetof(Vertex, u), 0, NoAttribute) &&
                   Pixel(16, 128, expected);
        };
        if(!sampleRow(17, Red))
        {
            return false;
        }
        row[17] = Blue;
        if(!sampleRow(17, Blue))
        {
            return false;
        }
        row.back() = Green;
        if(!sampleRow(32, Green))
        {
            return false;
        }
        // P8 content includes both the index plane and the live palette.
        int indexedKey = 0;
        unsigned long palette[256] = { Red, Green };
        const unsigned long offsets[2] = {};
        std::uint8_t index = 0;
        const auto drawIndexedColor = [&](int x)
        {
            return vk::RendererSetTexture(0, &indexedKey, &index, 1, 1, 1, 41,
                                          palette, offsets) &&
                   Draw(x, 80, 0xFFFFFFFFu);
        };
        if(!drawIndexedColor(8))
        {
            return false;
        }
        palette[0] = Blue;
        if(!drawIndexedColor(40))
        {
            return false;
        }
        index = 1;
        if(!drawIndexedColor(72) || !Pixel(16, 88, Red) ||
           !Pixel(48, 88, Blue) || !Pixel(80, 88, Green))
        {
            return false;
        }
        // A state block identifies the palette as well as the index plane.
        // The second palette can be edited in place without touching the first.
        const auto bindSwizzledPalette = [&](unsigned slot, unsigned long color)
        {
            index = 0;
            palette[0] = color;
            return vk::RendererSetTexture(0, &indexedKey, &index, 1, 1, 1, 41,
                                          palette, offsets, false, slot);
        };
        if(!bindSwizzledPalette(1, Red) || !vk::RendererStateBlockCapture(3) ||
           !bindSwizzledPalette(2, Blue) || !Draw(104, 80, 0xFFFFFFFFu) ||
           !bindSwizzledPalette(2, Green) || !Draw(136, 80, 0xFFFFFFFFu) ||
           !vk::RendererStateBlockApply(3) || !Draw(168, 80, 0xFFFFFFFFu) ||
           !Pixel(112, 88, Blue) || !Pixel(144, 88, Green) || !Pixel(176, 88, Red))
            return false;
        vk::RendererStateBlockDelete(3);
        vk::RendererReleaseTexture(&indexedKey);
        // Rebinding identical DXT data after an unbind must restore the
        // stage. Changing the same source buffer must invalidate the image.
        int dxtKey = 0;
        constexpr unsigned int Dxt1 = 0x31545844;
        std::array<std::uint16_t, 4> block = { 0xF800, 0, 0, 0 };
        if(!vk::RendererSetTexture(0, &dxtKey, block.data(), 8, 4, 4, Dxt1) ||
           !vk::RendererSetTexture(0, nullptr, nullptr, 0, 0, 0, 0) ||
           !vk::RendererSetTexture(0, &dxtKey, block.data(), 8, 4, 4, Dxt1) ||
           !Draw(200, 40, 0xFFFFFFFFu))
        {
            return false;
        }
        block[0] = 0x001F;
        if(!vk::RendererSetTexture(0, &dxtKey, block.data(), 8, 4, 4, Dxt1) ||
           !Draw(232, 40, 0xFFFFFFFFu) ||
           !Pixel(208, 48, Red) || !Pixel(240, 48, Blue))
        {
            return false;
        }
        // Keep a texture bound on stage 1 while cycling beyond the cache's
        // capacity on stage 0. Unbound stages must retain the white dummy.
        int pinnedKey = 0;
        std::array<int, 1032> keys = {};
        if(!vk::RendererSetTexture(1, &pinnedKey, &Green, 4, 1, 1, 21))
        {
            return false;
        }
        for(auto& cacheKey : keys)
        {
            if(!vk::RendererSetTexture(0, &cacheKey, &Red, 4, 1, 1, 21) ||
               !Draw(104, 40, 0xFFFFFFFFu))
            {
                return false;
            }
        }
        if(vk::RendererRebindStageTexture(0, &keys.front()) ||
           !vk::RendererRebindStageTexture(0, &keys.back()))
        {
            return false;
        }
        vk::RendererSetTextureOp(1, 0, 2); // SELECTARG1 = texture
        if(!Draw(136, 40, 0xFFFFFFFFu) || !Pixel(144, 48, Green))
        {
            return false;
        }
        vk::RendererSetTexture(1, nullptr, nullptr, 0, 0, 0, 0);
        if(!Draw(168, 40, 0xFFFFFFFFu) || !Pixel(176, 48, 0xFFFFFFu))
        {
            return false;
        }
        vk::RendererSetTextureOp(1, 0, 1);
        int key = 0;
        vk::RendererSetRenderTarget(&key, 64, 64, nullptr, &key);
        vk::RendererClear(1, Green, 1, 0);
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        if(!vk::RendererSetStageRenderTargetTexture(0, &key) || !Draw(8, 8, 0xFFFFFFFFu))
        {
            return false;
        }
        vk::RendererSetTexture(0, nullptr, nullptr, 0, 0, 0, 0);
        return Draw(40, 8, Red) && Pixel(16, 16, Green) && Pixel(48, 16, Red);
    }
    if(std::strcmp(scenario, "texture_benchmark") == 0)
    {
        // One changed 128x128 texture and 63 identical rebinds per frame.
        // Consume every binding. Read back once after all timed presents.
        int key = 0;
        std::vector<std::uint32_t> pixels(128 * 128);
        for(unsigned frame = 0; frame < 36; ++frame)
        {
            std::fill(pixels.begin(), pixels.end(), (frame & 1u) ? Green : Red);
            for(unsigned draw = 0; draw < 64; ++draw)
            {
                if(!vk::RendererSetTexture(0, &key, pixels.data(), 512, 128, 128, 21) ||
                   !Draw(8, 8, 0xFFFFFFFFu))
                {
                    return false;
                }
            }
            if(!vk::PresentFrame(nullptr, 0, 0, 0))
            {
                return false;
            }
        }
        return Pixel(16, 16, Green);
    }
    if(std::strcmp(scenario, "descriptors") == 0)
    {
        // Alternate samplers to exhaust the pool even with adjacent reuse.
        // Each second draw shares the set. Repeat after recycling slots.
        for(unsigned int i = 0; i < 3200; ++i)
        {
            vk::RendererSetSamplerState(0, 0, (i & 1u) ? 1 : 3);
            if(!Draw(8, 8, Red) || !Draw(40, 8, Blue))
            {
                return false;
            }
        }
        return Draw(40, 8, Green) && Pixel(16, 16, Red) && Pixel(48, 16, Green);
    }
    if(std::strcmp(scenario, "state_block") == 0)
    {
        // P6 state blocks: capture the live state, mutate it, and verify the
        // apply restores the write mask and rebinds the stage texture from
        // the upload cache.
        int textureKey = 0;
        if(!vk::RendererSetTexture(0, &textureKey, &Red, 4, 1, 1, 21) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, Red))
        {
            return false;
        }
        if(!vk::RendererStateBlockCapture(1))
        {
            return false;
        }
        vk::RendererSetTexture(0, nullptr, nullptr, 0, 0, 0, 0);
        vk::RendererSetRasterState(168, 2); // green-only write mask
        if(!Draw(40, 8, Green) || !Pixel(48, 16, 0x00FFFFu))
        {
            return false;
        }
        if(!vk::RendererStateBlockApply(1))
        {
            return false;
        }
        // The restored mask must write all channels again and the restored
        // stage-0 binding must sample the red texture (not the white dummy).
        if(!Draw(40, 8, 0xFFFFFFFFu) || !Pixel(48, 16, Red))
        {
            return false;
        }
        // Select diffuse RGB and complemented texture alpha, then restore
        // both independent argument selectors and the alpha operation.
        vk::RendererSetTextureOp(0, 0, 2);
        vk::RendererSetTextureOp(0, 1, 0);
        vk::RendererSetTextureOp(0, 3, 3);    // SELECTARG2
        vk::RendererSetTextureOp(0, 4, 0);    // DIFFUSE
        vk::RendererSetTextureOp(0, 5, 0x12); // TEXTURE | COMPLEMENT
        if(!vk::RendererStateBlockCapture(2) || !Draw(72, 8, Green) ||
           !Pixel(80, 16, 0x0000FF00u, true))
        {
            return false;
        }
        vk::RendererSetTextureOp(0, 3, 4); // MODULATE
        vk::RendererSetTextureOp(0, 4, 2);
        vk::RendererSetTextureOp(0, 5, 1);
        if(!Draw(104, 8, 0x400000FFu) || !Pixel(112, 16, 0x400000FFu, true) ||
           !vk::RendererStateBlockApply(2))
        {
            return false;
        }
        return Draw(136, 8, Green) && Pixel(144, 16, 0x0000FF00u, true);
    }
    if(std::strcmp(scenario, "lifetime") == 0)
    {
        // The same bytes must preserve alpha in A8 and force it to one in X8.
        const std::uint32_t transparent = 0x0000FF00u;
        int formatKey = 0;
        if(!vk::RendererSetTexture(0, &formatKey, &transparent, 4, 1, 1, 21) ||
           !Draw(72, 8, 0xFFFFFFFFu) || !Pixel(80, 16, transparent, true) ||
           !vk::RendererSetTexture(0, &formatKey, &transparent, 4, 1, 1, 22) ||
           !Draw(104, 8, 0xFFFFFFFFu) || !Pixel(112, 16, Green, true))
        {
            return false;
        }
        vk::RendererReleaseTexture(&formatKey);
        // P6 resource lifetime: a released host key must not serve stale
        // cached content, and its registry entry must be gone.
        int keyA = 0;
        if(!vk::RendererSetTexture(0, &keyA, &Red, 4, 1, 1, 21) ||
           !Draw(8, 8, 0xFFFFFFFFu) || !Pixel(16, 16, Red))
        {
            return false;
        }
        vk::RendererReleaseTexture(&keyA);
        // The released key is no longer cached: a rebind binds white, not
        // the red upload that existed before the release.
        if(vk::RendererRebindStageTexture(0, &keyA))
        {
            return false;
        }
        if(!Draw(40, 8, 0xFFFFFFFFu) || !Pixel(48, 16, 0xFFFFFFu))
        {
            return false;
        }
        // A recycled pointer re-uploads fresh content normally.
        if(!vk::RendererSetTexture(0, &keyA, &Blue, 4, 1, 1, 21) ||
           !Draw(72, 8, 0xFFFFFFFFu) || !Pixel(80, 16, Blue))
        {
            return false;
        }
        // Render-target release: the registry entry and any stage override
        // view referencing it are gone; sampling falls back to the
        // ordinary stage texture (the white dummy here). The RT is keyed by
        // its owning texture (slice C), so the override resolves by that.
        int rtKey = 0;
        vk::RendererSetRenderTarget(&rtKey, 64, 64, nullptr, &rtKey);
        vk::RendererClear(1, Green, 1, 0);
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        if(!vk::RendererSetStageRenderTargetTexture(0, &rtKey))
        {
            return false;
        }
        vk::RendererReleaseRenderTarget(&rtKey);
        if(vk::RendererSetStageRenderTargetTexture(0, &rtKey))
        {
            return false;
        }
        return Draw(104, 8, 0xFFFFFFFFu) && Pixel(112, 16, 0xFFFFFFu);
    }
    if(std::strcmp(scenario, "raster") == 0)
    {
        vk::RendererSetRasterState(19, 5); // SRCALPHA
        vk::RendererSetRasterState(20, 6); // INVSRCALPHA
        vk::RendererSetRasterState(27, 1);
        if(!Draw(8, 8, 0x80FF0000u) || !Pixel(16, 16, 0x80007Fu, false, 1))
        {
            return false;
        }
        vk::RendererSetRasterState(27, 0);
        if(!Draw(40, 8, Red))
        {
            return false;
        }
        vk::RendererSetRasterState(168, 2); // green-only write mask
        if(!Draw(40, 8, Green) || !Pixel(48, 16, 0xFFFF00u))
        {
            return false;
        }
        vk::RendererSetRasterState(168, 15);
        vk::RendererSetRasterState(15, 1);
        vk::RendererSetRasterState(24, 128);
        const bool passes[8] = { false, false, true, true, false, false, true, true };
        for(unsigned int function = 1; function <= 8; ++function)
        {
            vk::RendererSetRasterState(25, function);
            const auto x = 8 + (function - 1) * 24;
            if(!Draw(static_cast<float>(x), 40, 0x80FF0000u) ||
               !Pixel(x + 8, 48, passes[function - 1] ? Red : Blue))
            {
                return false;
            }
        }
        vk::RendererSetRasterState(15, 0);
        using cxbx::d3d8::HostCullMode;
        static_assert(HostCullMode(false, 0x404, 0x900) == 1);
        static_assert(HostCullMode(true, 0x405, 0x901) == 2);
        static_assert(HostCullMode(true, 0x404, 0x901) == 3);
        vk::RendererSetRasterState(22, HostCullMode(true, 0x404, 0x900));
        if(!Draw(8, 72, Red) || !Pixel(16, 80, Blue))
        {
            return false;
        }
        vk::RendererSetRasterState(22, HostCullMode(true, 0x408, 0x900));
        if(!Draw(8, 72, Red) || !Pixel(16, 80, Blue))
            return false;
        vk::RendererSetRasterState(22, HostCullMode(true, 0x405, 0x900));
        return Draw(40, 72, Green) && Pixel(48, 80, Green);
    }
    if(std::strcmp(scenario, "present_lifetime") == 0)
    {
        // Release immediately after Swap, then reuse the same key with a
        // different image. Alternate raw and renderer submissions without
        // an intervening readback to exercise acquire semaphore ownership.
        int key = 0;
        const std::uint32_t raw[] = { Blue, Red, Green, Blue };
        for(unsigned frame = 0; frame < 8; ++frame)
        {
            const auto color = frame & 1u ? Green : Red;
            if(!vk::RendererSetTexture(0, &key, &color, 4, 1, 1, 21) ||
               !Draw(8, 8, 0xFFFFFFFFu) || !vk::PresentFrame(nullptr, 0, 0, 0))
            {
                return false;
            }
            vk::RendererReleaseTexture(&key);
            if(!Pixel(16, 16, color) || !vk::PresentFrame(nullptr, 0, 0, 0) ||
               !vk::PresentExternalFrame(raw, 2, 2, 8) || !vk::PresentFrame(nullptr, 0, 0, 0))
            {
                return false;
            }
        }
        // Wrap the upload ring twice without a readback, then shut down
        // with both slots submitted.
        for(unsigned i = 0; i < 6; ++i)
        {
            if(!vk::PresentExternalFrame(raw, 2, 2, 8))
            {
                return false;
            }
        }
        return true;
    }
    if(std::strcmp(scenario, "present") == 0)
    {
        static_assert(vk::FitPresentArea(640, 480, 1920, 1080).x == 240);
        static_assert(vk::FitPresentArea(640, 480, 320, 480).y == 120);
        static_assert(vk::FitPresentArea(640, 480, 1280, 960).width == 1280);
        static_assert(vk::FitPresentArea(640, 480, 1, 1).height == 1);
        // Compare padded rows with the original pixel-center formula,
        // including a partial block and bars on both axes.
        for(unsigned width : { 1u, 7u, 1024u, 1031u })
        {
            constexpr unsigned height = 5;
            const unsigned pitch = width * 4 + 3;
            std::vector<std::uint8_t> source(pitch * height);
            for(size_t i = 0; i < source.size(); ++i)
                source[i] = static_cast<std::uint8_t>(i);
            for(unsigned target : { 1u, 5u, width, width * 2, 2063u })
            {
                constexpr unsigned rows = 11;
                const auto area = vk::FitPresentArea(width, height, target, rows);
                std::vector<std::uint32_t> actual(target * rows, Red);
                std::vector<std::uint32_t> expected(target * rows);
                vk::CopyScanout(source.data(), width, height, pitch, actual.data(), target, rows);
                for(unsigned y = 0; y < area.height; ++y)
                {
                    const unsigned sy = (2 * y + 1) * height / (2 * area.height);
                    for(unsigned x = 0; x < area.width; ++x)
                    {
                        const unsigned sx = (2 * x + 1) * width / (2 * area.width);
                        std::memcpy(&expected[(area.y + y) * target + area.x + x],
                                    source.data() + sy * pitch + sx * 4, 4);
                    }
                }
                if(actual != expected)
                    return false;
            }
        }
        static unsigned deadlines = 0;
        deadlines = 0;
        for(unsigned int i = 0; i < 8; ++i)
        {
            cxbx::d3d8::PresentPacing pacing([]
                                             { ++deadlines; });
            if(!vk::RendererClear(1, (i & 1u) ? Green : Red, 1, 0) ||
               !Draw(8, 8, Blue) ||
               !vk::PresentFrame(nullptr, 0, 0, 0, &pacing) || deadlines != i + 1)
            {
                return false;
            }
            // The caller's fallback must not wait a second time.
            pacing.Wait();
            if(deadlines != i + 1)
            {
                return false;
            }
        }
        // A second back buffer presents its own pixels without replacing
        // buffer zero. Rebinding the same key as a texture resets that role.
        int second = 0;
        std::vector<std::uint32_t> displayed(Width * Height);
        if(!vk::RendererSetRenderTarget(&second, Width, Height, nullptr, nullptr, true) ||
           !vk::RendererClear(1, Red, 1, 0) || !vk::PresentFrame(nullptr, 0, 0, 0) ||
           !vk::RendererReadPresentationTarget(displayed.data(), Width * 4) ||
           displayed[100 * Width + 100] != Red || !Pixel(100, 100, Green) ||
           !vk::RendererSetRenderTarget(&second, Width, Height, nullptr, &second) ||
           !vk::RendererReadPresentationTarget(displayed.data(), Width * 4) ||
           displayed[100 * Width + 100] != Green ||
           !vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr))
            return false;
        // A zero-size client can outlive several present calls. Restoring
        // it must recreate the swapchain without losing guest pixels.
        if(!SetWindowPos(window, nullptr, 0, 0, 0, 0,
                         SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE) ||
           !vk::PresentFrame(nullptr, 0, 0, 0) ||
           !vk::PresentFrame(nullptr, 0, 0, 0))
        {
            return false;
        }
        // Recreate with bars on opposite axes. Backbuffer readback must
        // continue to address the original 640 by 480 guest surface.
        for(int width : { 960, 320 })
        {
            if(!SetWindowPos(window, nullptr, 0, 0, width, Height,
                             SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE) ||
               !vk::PresentFrame(nullptr, 0, 0, 0) ||
               !vk::PresentFrame(nullptr, 0, 0, 0))
            {
                return false;
            }
        }
        // Reacquire the same images repeatedly, then switch back to the
        // renderer. Raw uploads must leave the guest target untouched.
        const std::uint32_t padded[] = { Red, Green, 0, Blue, Red, 0 };
        for(unsigned i = 0; i < 16; ++i)
        {
            if(!vk::PresentExternalFrame(padded, 2, 2, 12))
                return false;
        }
        return vk::PresentFrame(nullptr, 0, 0, 0) && Pixel(100, 100, Green) && Pixel(16, 16, Blue);
    }
    if(std::strcmp(scenario, "overlay") == 0)
    {
        // Padded rows, BGRA channel order, scaling and source ownership. An
        // overlay must bypass guest viewport, target and color/alpha state.
        std::array<std::uint32_t, 6> movie = { Red, Green, 0, Blue, 0xFFFFFFFFu, 0 };
        if(vk::RendererComposeOverlay(movie.data(), 2, 2, 4) || !Pixel(100, 100, Blue))
        {
            return false;
        }
        int textureKey = 0;
        const std::uint32_t texel = Green;
        if(!vk::RendererSetTexture(0, &textureKey, &texel, 4, 1, 1, 21))
        {
            return false;
        }
        vk::RendererSetTextureOp(0, 0, 2); // SELECTARG1 (texture)
        int targetKey = 0;
        vk::RendererSetRenderTarget(&targetKey, 64, 64, nullptr, nullptr);
        vk::RendererSetViewport({ .width = 64, .height = 64 });
        vk::RendererClear(1, Red, 1, 0);
        vk::RendererSetRasterState(168, 0); // no guest color writes
        vk::RendererSetRasterState(15, 1);  // alpha test
        vk::RendererSetRasterState(25, 1);  // NEVER
        if(!vk::RendererComposeOverlay(movie.data(), 2, 2, 12))
        {
            return false;
        }
        movie.fill(0); // the queued upload must already own its bytes
        if(!Pixel(0, 0, Red) || !Pixel(Width - 1, 0, Green) ||
           !Pixel(0, Height - 1, Blue) || !Pixel(Width - 1, Height - 1, 0xFFFFFFFFu))
        {
            return false;
        }
        std::array<std::uint32_t, 64 * 64> target = {};
        if(!Draw(8, 8, Blue) || !vk::RendererReadTarget(target.data(), 64 * 4) ||
           target[16 * 64 + 16] != Red)
        {
            return false;
        }
        vk::RendererSetRasterState(168, 15);
        if(!Draw(8, 8, Blue) || !vk::RendererReadTarget(target.data(), 64 * 4) ||
           target[16 * 64 + 16] != Red)
        {
            return false;
        }
        vk::RendererSetRasterState(15, 0);
        if(!Draw(8, 8, Blue) || !vk::RendererReadTarget(target.data(), 64 * 4) ||
           target[16 * 64 + 16] != Green || target[40 * 64 + 40] != Red)
        {
            return false;
        }
        // Repeated uploads and a resolution change must replace the movie,
        // without retaining the prior staging bytes or destroying in-flight work.
        movie.fill(Blue);
        if(!vk::RendererComposeOverlay(movie.data(), 2, 2, 12))
        {
            return false;
        }
        movie.fill(Green);
        if(!vk::RendererComposeOverlay(movie.data(), 2, 2, 12) || !Pixel(100, 100, Green) ||
           !vk::RendererComposeOverlay(&texel, 1, 1, 4) ||
           !vk::PresentFrame(nullptr, 0, 0, 0) || !Pixel(100, 100, Green))
        {
            return false;
        }
        // Ending the overlay does not leave a persistent compositor enabled.
        vk::RendererSetRenderTarget(nullptr, 0, 0, nullptr, nullptr);
        return vk::RendererClear(1, Blue, 1, 0) && Pixel(100, 100, Blue);
    }
    if(std::strcmp(scenario, "cpu_fallback") == 0)
    {
        // The CPU vertex-fallback layout (EmuVshCpuVertex) that
        // EmuVshDrawPrimitiveUp submits whenever a title's vertex program
        // cannot be translated: Turok Evolution draws its whole frontend and
        // world this way. Position, diffuse, four vec4 texcoord sets and the
        // o[FOG] float are spread over 144 bytes, and the vertices carry a
        // small rhw with z just under 1.0 -- unlike the compact layouts
        // above.
        struct CpuVertex
        {
            float x, y, z, rhw;
            float pointSize;
            std::uint32_t diffuse;
            std::uint32_t specular;
            float texCoords[4][4];
            float clipPosition[4];
            float diffuseComponents[4];
            float specularComponents[4];
            float fogValue;
        };
        static_assert(sizeof(CpuVertex) == 144 && offsetof(CpuVertex, diffuse) == 20 &&
                          offsetof(CpuVertex, texCoords) == 28 &&
                          offsetof(CpuVertex, fogValue) == 140,
                      "the draw must submit the production layout at its "
                      "production offsets");

        // Turok Evolution's one-combiner material, r0.rgb = t0.rgb.
        std::array<std::uint32_t, 60> shader = {};
        shader[8] = 0x200C0300;
        shader[9] = 0x00001180;
        shader[34] = 0xC8200000;
        shader[45] = 0x000000C0;
        shader[53] = 0x00011101;
        shader[54] = 0x00000001;
        shader[57] = shader[58] = 0xFFFFFFFFu;
        vk::RendererSetPixelShader(shader.data());

        // One texel of this 2x2 texture per screen quadrant.
        const std::array<std::uint32_t, 4> texels = { Red, Green, Blue, 0xFFFFFFFFu };
        int textureKey = 0;
        if(!vk::RendererSetTexture(0, &textureKey, texels.data(), 8, 2, 2, 21))
        {
            return false;
        }

        vk::RendererSetDepthState(0, 1);   // ZENABLE
        vk::RendererSetDepthState(1, 1);   // ZWRITEENABLE
        vk::RendererSetDepthState(2, 4);   // LEQUAL
        vk::RendererSetRasterState(22, 2); // D3DCULL_CW
        if(!vk::RendererClear(3, Blue, 1.0f, 0))
        {
            return false;
        }

        // A 128x128 quad at (ox, oy). Corners run top-left, top-right,
        // bottom-left, bottom-right; uv[corner] is texcoord set 0.
        const auto quad = [&](float ox, float oy, float z,
                              const float (&uv)[4][4], float fog, bool clockwise,
                              std::uint32_t diffuse = 0xFF000000u)
        {
            static constexpr int order[2][6] = {
                { 0, 2, 1, 2, 3, 1 }, // counterclockwise
                { 0, 1, 2, 1, 3, 2 }, // clockwise
            };
            std::array<CpuVertex, 6> verts{};
            for(std::size_t i = 0; i < verts.size(); ++i)
            {
                const int corner = order[clockwise ? 1 : 0][i];
                CpuVertex& v = verts[i];
                v.x = ox + ((corner & 1) != 0 ? 128.0f : 0.0f);
                v.y = oy + ((corner & 2) != 0 ? 128.0f : 0.0f);
                v.z = z;
                v.rhw = 0.0016238f;
                v.pointSize = 1.0f;
                v.diffuse = diffuse;
                v.specular = 0x804080C0u;
                for(std::uint32_t set = 0; set < 4; ++set)
                {
                    // Only set 0 is sampled; the rest must stay inert even
                    // when they name another texel.
                    v.texCoords[set][0] = set == 0 ? uv[corner][0] : 0.75f;
                    v.texCoords[set][1] = set == 0 ? uv[corner][1] : 0.75f;
                    v.texCoords[set][2] = 0.0f;
                    v.texCoords[set][3] = 1.0f;
                }
                v.clipPosition[0] = v.clipPosition[1] = 7.0f;
                v.clipPosition[2] = v.clipPosition[3] = 7.0f;
                v.diffuseComponents[0] = v.diffuseComponents[1] = 2.0f;
                v.diffuseComponents[2] = v.diffuseComponents[3] = 2.0f;
                v.specularComponents[0] = v.specularComponents[1] = 3.0f;
                v.specularComponents[2] = v.specularComponents[3] = 3.0f;
                v.fogValue = fog;
            }
            return vk::RendererDrawUP(4, 2, verts.data(), sizeof(CpuVertex),
                                      offsetof(CpuVertex, diffuse),
                                      offsetof(CpuVertex, texCoords), 4,
                                      offsetof(CpuVertex, fogValue), offsetof(CpuVertex, specular));
        };
        const float quadrant[4][4] = { { 0, 0, 0, 1 }, { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 1, 1, 0, 1 } };
        const float whiteTexel[4][4] = { { 0.75f, 0.75f, 0, 1 }, { 0.75f, 0.75f, 0, 1 }, { 0.75f, 0.75f, 0, 1 }, { 0.75f, 0.75f, 0, 1 } };

        // z = 0.9998686 at rhw = 0.0016238 must pass LEQUAL against the
        // cleared far plane, land at the submitted screen position and read
        // texcoord set 0.
        if(!quad(16, 16, 0.9998686f, quadrant, 1.0f, false) ||
           !Pixel(48, 48, Red) || !Pixel(112, 48, Green) ||
           !Pixel(48, 112, Blue) || !Pixel(112, 112, 0xFFFFFFu))
        {
            return false;
        }
        // A farther draw over it fails the depth test; a nearer one replaces it.
        if(!quad(16, 16, 0.99999f, whiteTexel, 1.0f, false) || !Pixel(48, 48, Red) ||
           !quad(16, 16, 0.5f, whiteTexel, 1.0f, false) || !Pixel(48, 48, 0xFFFFFFu))
        {
            return false;
        }
        // The o[FOG] float at offset 140: mode NONE passes it through.
        vk::RendererSetFogColor(Green);
        vk::RendererSetFogState(1, 0, 0x3F800000u, 0x3F800000u, 0x3F800000u);
        if(!quad(176, 16, 0.9998686f, quadrant, 0.0f, false) ||
           !Pixel(208, 48, Green) ||
           !quad(336, 16, 0.9998686f, quadrant, 1.0f, false) ||
           !Pixel(368, 48, Red))
        {
            return false;
        }
        vk::RendererSetFogState(0, 0, 0u, 0x3F800000u, 0x3F800000u);
        // D3DCULL_CW rejects the clockwise winding; D3DCULL_NONE draws it.
        if(!quad(16, 176, 0.9998686f, quadrant, 1.0f, true) || !Pixel(48, 208, Blue))
        {
            return false;
        }
        vk::RendererSetRasterState(22, 1); // D3DCULL_NONE
        if(!quad(16, 176, 0.9998686f, quadrant, 1.0f, true) || !Pixel(48, 208, Red))
        {
            return false;
        }
        // Fixed-function specular is added after texturing, before fog.
        // The secondary alpha must not replace the primary alpha.
        vk::RendererSetPixelShader(nullptr);
        vk::RendererSetTextureOp(0, 0, 2); // SELECTARG1
        vk::RendererSetTextureOp(0, 1, 0); // DIFFUSE
        vk::RendererSetTextureOp(0, 3, 2);
        vk::RendererSetTextureOp(0, 4, 0);
        vk::RendererSetRasterState(29, 1);
        vk::RendererSetFogState(1, 3, 0, 0x40000000u, 0x3F800000u);
        if(!quad(336, 176, 0.5f, whiteTexel, 1.0f, false) ||
           !Pixel(368, 208, 0xFF20C060u, true, 1))
        {
            return false;
        }
        // Negative fog coordinates cannot amplify the incoming color.
        vk::RendererSetFogState(1, 1, 0, 0x3F800000u, 0x3F800000u);
        if(!quad(336, 176, 0.4f, whiteTexel, -1.0f, false) ||
           !Pixel(368, 208, 0xFF4080C0u, true, 1))
        {
            return false;
        }
        vk::RendererSetRasterState(29, 0);
        vk::RendererSetFogState(0, 0, 0, 0x3F800000u, 0x3F800000u);
        vk::RendererSetRasterState(60, 0xFF404040u);
        vk::RendererSetTextureOp(0, 1, 4); // SPECULAR
        vk::RendererSetTextureOp(0, 2, 3); // TFACTOR
        constexpr std::uint32_t expected[] = {
            0xFF60A0E0u, 0xFF90A0B0u, 0xFF60A0E0u, 0xFFB0A090u, 0x00000000u
        };
        for(unsigned op = 18; op <= 22; ++op)
        {
            vk::RendererSetTextureOp(0, 0, op);
            if(!quad(336, 176, 0.3f, whiteTexel, 1.0f, false) ||
               !Pixel(368, 208, expected[op - 18], true, 1))
            {
                return false;
            }
        }
        // The secondary color feeds V1 independently of the fog coordinate.
        // Blend V1 * T0 with green via FOG.a, preserving V1.a.
        shader[34] = 0x05200000;
        shader[8] = 0x130F0300;
        shader[9] = 0x0C081500;
        vk::RendererSetPixelShader(shader.data());
        vk::RendererSetFogState(1, 0, 0, 0x3F800000u, 0x3F800000u);
        if(!quad(176, 176, 0.5f, whiteTexel, 0.25f, false) ||
           !Pixel(208, 208, 0x8010DF30u, true, 1))
        {
            return false;
        }
        // Compare two through seven stages against the register interpreter.
        // Clearing the unused V1+R0 clamp bit forces the general path without
        // changing any live operand. Test RGB, both alpha routes and fog.
        const std::uint32_t samples[] = { 0x80604080, 0xFFC04080, 0xFF4090C0 };
        int keys[3]{};
        for(unsigned i = 0; i < 3; ++i)
        {
            if(!vk::RendererSetTexture(i == 0 ? 0 : i + 1, &keys[i], &samples[i], 4, 1, 1, 21))
            {
                return false;
            }
        }
        std::vector<std::uint32_t> reference(Width * Height);
        for(unsigned count = 2; count <= 7; ++count)
        {
            shader.fill(0);
            unsigned stage = 0;
            const auto emit = [&](unsigned rgb, unsigned alpha, unsigned rgbOut, unsigned alphaOut) {
                shader[34 + stage] = rgb;
                shader[stage] = alpha;
                shader[45 + stage] = rgbOut;
                shader[26 + stage] = alphaOut;
                ++stage;
            };
            const bool texturedAlpha = count % 2 != 0;
            emit(0xC4200000, 0xD4301010, 0xD0, 0xD0);
            if(texturedAlpha)
            {
                emit(0, 0xD4D81010, 0, 0xC0);
            }
            if(count >= 6)
            {
                emit(0xCDA00000, 0xCDB01010, 0x90, 0x90);
                emit(0xCDCAC92A, 0xDDDAD93A, 0xD00, 0xD00);
            }
            if(count >= 4)
            {
                emit(0xCBD52035, 0xDBD53035, 0xB00, 0xB00);
                emit(0xCDCB0000, 0xDDDB1010, 0xD0, 0xD0);
            }
            emit(0xC8CD0000, texturedAlpha ? 0xD1DC1010 : 0, 0x100C0, texturedAlpha ? 0xC0 : 0);
            shader[8] = count < 4 ? 0x200C0300 : 0x130C0300;
            shader[9] = texturedAlpha ? 0x1C00 : 0x1100;
            shader[10 + count - 1] = 0xC0000000;
            shader[43] = 0x60000000;
            shader[53] = 0x11100 | count;
            shader[54] = count < 4 ? 1 : (count < 6 ? 0x8001 : 0x8401);
            shader[57] = shader[59] = 0xFFFFFFFFu;
            vk::RendererSetPixelShader(shader.data());
            if(!quad(16, 320, 0.25f, quadrant, 0.75f, false, 0x804080C0) ||
               !vk::RendererReadMainTarget(reference.data(), Width * 4))
            {
                return false;
            }
            shader[9] |= 0x80;
            vk::RendererSetPixelShader(shader.data());
            const auto expected = reference[352 * Width + 48];
            if((expected >> 24) != (texturedAlpha ? 48u : 96u) ||
               !quad(176, 320, 0.25f, quadrant, 0.75f, false, 0x804080C0) ||
               !Pixel(208, 352, expected, true, 1))
            {
                return false;
            }
        }
        return true;
    }
    return false;
}
} // namespace

int main(int argc, char** argv)
{
    char enabled[8] = {};
    if(GetEnvironmentVariableA("CXBX_TEST_VULKAN", enabled, sizeof(enabled)) != 1 || enabled[0] != '1')
    {
        std::puts("SKIP: set CXBX_TEST_VULKAN=1 to run on a Windows Vulkan GPU");
        return 77;
    }
    if(argc != 2)
    {
        return 1;
    }
    HWND window = CreateWindowExW(0, L"STATIC", L"Vulkan renderer regression", WS_POPUP,
                                  0, 0, Width, Height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if(window == nullptr)
    {
        return 1;
    }
    const bool ready =
        vk::Initialize(window, true, true) && vk::RendererValid();
    const bool passed = ready && Run(argv[1], window);
    vk::Shutdown();
    DestroyWindow(window);
    const unsigned int errors = vk::ValidationErrorCount();
    if(errors != 0)
    {
        std::fprintf(stderr, "Vulkan validation reported %u error(s)\n", errors);
    }
    return passed && errors == 0 ? 0 : 1;
}
