// Production Vulkan replay for the raw dashboard's two-target render stream.
#include "nv2a_gpu_trace.h"
#include "nv2a_gpu_vertex.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_renderer.h"
#include "core/nv2a_capture.h"

#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <vector>

namespace vk = cxbx::d3d8::vulkan;

namespace
{
using namespace cxbx::nv2a::trace;
using namespace cxbx::nv2a;

void* Key(Word offset)
{
    return reinterpret_cast<void*>(static_cast<std::uintptr_t>(offset));
}

struct Replay
{
    FILE* file;
    Word frame{}, draws{}, clears{}, indexed{}, resolves{}, scene{}, bound{};
    std::vector<Vertex> vertices;
    std::vector<std::uint16_t> indices;
    std::vector<unsigned char> texture;
    bool legacy{};
    bool hasStencil{};
    bool hasClip{};
    Word programmed{}, fixed{};
    std::vector<PgraphVertexProgramInput> inputs;
    std::vector<PgraphVertexComponents> attribute;
    std::vector<Vertex> transformed;

    template <class T>
    bool Read(T& value)
    {
        return std::fread(&value, sizeof(value), 1, file) == 1;
    }

    bool Bind(unsigned stage, const Texture& tex)
    {
        if(!tex.offset)
            return vk::RendererSetTexture(stage, nullptr, nullptr, 0, 0, 0, 0);
        if(!tex.Bytes())
            return false;
        if(tex.offset == scene)
        {
            if(bound || tex.width != 1280 || tex.height != 960 || tex.format != 21 ||
               !vk::RendererSetStageRenderTargetTexture(stage, Key(scene)))
                return false;
            ++resolves;
        }
        else
        {
            if(tex.width == 1280 && tex.height == 960)
                return false;
            texture.resize(tex.Bytes());
            if(std::fread(texture.data(), 1, texture.size(), file) != texture.size() ||
               !vk::RendererSetTexture(stage, Key(tex.offset), texture.data(),
                                       tex.Pitch(), tex.width, tex.height, tex.format))
                return false;
        }
        vk::RendererSetSamplerState(stage, 0, tex.address & 7u);
        vk::RendererSetSamplerState(stage, 1, (tex.address >> 8u) & 7u);
        const auto mag = tex.filter & 0xFFFFu;
        const auto minFilter = tex.filter >> 16u;
        vk::RendererSetSamplerState(stage, 2, mag);
        vk::RendererSetSamplerState(stage, 3, minFilter ? minFilter : mag);
        return true;
    }

    bool Transform(const Draw& draw)
    {
        VertexBatch batch{};
        if(!Read(batch) || !batch.count || batch.count > MaxVertices ||
           batch.registerMask > 0xFFFF || batch.normalized > 15 ||
           (batch.primitive != 1 && batch.primitive < 5) || batch.primitive > 10 || batch.centerResolve > 1)
            return false;
        const auto& state = batch.transform;
        const bool quads = batch.primitive == 8 || batch.primitive == 9;
        const Word step = batch.primitive == 8 ? 4 : 2;
        if(quads && (batch.count < 4 || draw.indices))
            return false;
        const auto count = quads ? (1 + (batch.count - 4) / step) * 6 : batch.count;
        const bool sprites = batch.primitive == 1;
        if(sprites && (!batch.programmable || batch.textureProgram != 0x8000 || batch.centerResolve || batch.normalized))
        {
            return false;
        }
        const auto type = sprites ? 1u : (quads || batch.primitive == 5 ? 4u : (batch.primitive == 6 ? 5u : 6u));
        if(count != draw.count || type != draw.type)
            return false;

        PgraphRenderState render{};
        render.fogEnable = batch.fogEnable != 0;
        render.fogMode = batch.fogMode;
        render.fogGenMode = batch.fogGenMode;
        render.fogBias = batch.fogBias;
        render.fogScale = batch.fogScale;
        EmuNv2aTextureModes modes{};
        for(unsigned stage = 0; stage < 4; ++stage)
        {
            modes[stage] = (batch.textureProgram >> (stage * 5)) & 31u;
            if((batch.normalized & (1u << stage)) && !draw.textures[stage].Bytes())
                return false;
        }
        transformed.resize(batch.count);
        const auto pack = [&](Word index, const EmuNv2aRasterVertex& source)
        {
            auto& out = transformed[index];
            EmuNv2aPackPosition(out, source.Position, batch.depthFormat, source.Fog);
            // GPU3 packed a zero outside planar fog, included in its vertex CRC.
            if(!hasStencil && (!render.fogEnable || render.fogGenMode != 2u))
                out.Fog = 0.0f;
            out.Color = source.DiffuseColor;
            out.Secondary = source.SecondaryColor;
            const auto projected = EmuNv2aProjectRasterVertexTextures(source, modes);
            for(unsigned stage = 0; stage < 4; ++stage)
            {
                auto uv = projected.Stages[stage];
                if(stage == 0 && batch.centerResolve)
                {
                    uv.u -= 0.5f;
                    uv.v -= 0.5f;
                }
                if(batch.normalized & (1u << stage))
                {
                    uv.u = NormalizeLinearTextureCoordinate(uv.u, draw.textures[stage].width);
                    uv.v = NormalizeLinearTextureCoordinate(uv.v, draw.textures[stage].height);
                }
                out.Tex[stage][0] = uv.u;
                out.Tex[stage][1] = uv.v;
                out.Tex[stage][2] = modes[stage] == 4 ? source.TextureR[stage] : 0;
                out.Tex[stage][3] = modes[stage] == 4 ? source.TextureQ[stage] : 1;
            }
        };
        if(batch.programmable)
        {
            if(state.programInstructionCount > PgraphTransformProgramInstructionCount ||
               state.programStart >= state.programInstructionCount)
                return false;
            inputs.resize(batch.count);
            attribute.resize(batch.count);
            for(unsigned reg = 0; reg < PgraphVertexAttributeCount; ++reg)
            {
                const bool present = batch.registerMask & (1u << reg);
                if(present && std::fread(attribute.data(), sizeof(attribute.front()), batch.count, file) != batch.count)
                    return false;
                for(Word i = 0; i < batch.count; ++i)
                {
                    const auto& value = present ? attribute[i] : PgraphDefaultVertexComponents;
                    std::copy_n(value.data(), 4, inputs[i].data() + reg * 4);
                }
            }
            const auto code = std::span(state.program).first(state.programInstructionCount * 4u);
            const bool defaultDiffuseToWhite = batch.sampled && !XTL::VshDiagnostics::RasterProgramWritesDiffuseRgb(code, state.programStart);
            for(Word i = 0; i < batch.count; i += 4)
            {
                const float* lanes[4];
                XTL::VshDiagnostics::VertexShaderOutput output[4]{};
                for(unsigned lane = 0; lane < 4; ++lane)
                    lanes[lane] = inputs[i + lane < batch.count ? i + lane : i].data();
                if(!XTL::VshDiagnostics::ExecuteRasterVertexGroup(
                       code, state.programStart, state.constants.data(), lanes, output))
                    return false;
                for(unsigned lane = 0; lane < 4 && i + lane < batch.count; ++lane)
                {
                    pack(i + lane, EmuNv2aBuildVertexProgramRasterVertex(output[lane], defaultDiffuseToWhite, render));
                    if(sprites)
                        EmuNv2aPackSpriteSize(transformed[i + lane], output[lane].raster);
                }
            }
            programmed += batch.count;
        }
        else
        {
            for(Word i = 0; i < batch.count; ++i)
            {
                PgraphFixedFunctionVertexInput input;
                if(!Read(input))
                    return false;
                pack(i, EmuNv2aBuildFixedFunctionRasterVertex(input, state, batch.bakedViewport != 0, render));
            }
            fixed += batch.count;
        }
        if(quads)
        {
            constexpr Word quad[]{ 0, 1, 2, 0, 2, 3 };
            constexpr Word strip[]{ 0, 1, 3, 0, 3, 2 };
            for(Word i = 0; i < draw.count; ++i)
                vertices[i] = transformed[(i / 6) * step + (step == 4 ? quad[i % 6] : strip[i % 6])];
        }
        else
            vertices.swap(transformed);
        const auto crc = CaptureCrc32(vertices.data(), vertices.size() * sizeof(Vertex));
        if(crc != batch.vertexCrc)
            std::printf("vertex mismatch frame=%u draw=%u count=%u vp=%u expected=%08X got=%08X\n",
                        frame, draws, batch.count, batch.programmable, batch.vertexCrc, crc);
        return crc == batch.vertexCrc;
    }

    bool Submit(const Target& target)
    {
        Draw draw{};
        const auto bytes = hasClip ? sizeof(draw) : hasStencil ? offsetof(Draw, clip) : offsetof(Draw, stencil);
        if(std::fread(&draw, bytes, 1, file) != 1 ||
           ((legacy || draw.type != 1) && draw.type < 4) || draw.type > 6 ||
           draw.count < (draw.type == 1 ? 1u : 3u) || draw.count > MaxVertices ||
           draw.indices > 65536 ||
           (draw.indices && !(draw.type == 4 && draw.indices % 3 == 0) &&
            !(hasClip && draw.type == 5 && draw.indices >= 3)))
            return false;
        const int* clip = hasClip ? draw.clip : nullptr;
        if(clip && (clip[0] < 0 || clip[1] < 0 || clip[2] <= clip[0] || clip[3] <= clip[1] ||
                    unsigned(clip[2]) > target.width || unsigned(clip[3]) > target.height))
            return false;
        for(unsigned i = 0; i < std::size(draw.depth); ++i)
            vk::RendererSetDepthState(i, draw.depth[i]);
        for(unsigned i = 0; i < std::size(draw.raster); ++i)
            vk::RendererSetRasterState(RasterStates[i], draw.raster[i]);
        for(unsigned i = 0; i < (draw.stencil[0] ? std::size(draw.stencil) : 1u); ++i)
            vk::RendererSetRasterState(52 + i, draw.stencil[i]);
        vk::RendererSetFogColor(draw.fog);
        vk::RendererSetPixelShader(draw.shader[53] ? draw.shader : nullptr);
        for(unsigned i = 0; i < 4; ++i)
            if(!Bind(i, draw.textures[i]))
                return false;

        vertices.resize(draw.count);
        if(legacy ? std::fread(vertices.data(), sizeof(Vertex), draw.count, file) != draw.count : !Transform(draw))
            return false;
        ++draws;
        if(draw.type == 1)
        {
            return vk::RendererDrawUP(1, draw.count, vertices.data(), sizeof(Vertex), offsetof(Vertex, Color),
                                      offsetof(Vertex, Tex), 4, offsetof(Vertex, Fog), offsetof(Vertex, Secondary),
                                      EmuNv2aSpriteSizeOffset, clip);
        }
        if(!draw.indices)
            return vk::RendererDrawUP(draw.type, draw.type == 4 ? draw.count / 3 : draw.count - 2,
                                      vertices.data(), sizeof(Vertex), offsetof(Vertex, Color),
                                      offsetof(Vertex, Tex), 4, offsetof(Vertex, Fog), offsetof(Vertex, Secondary), 0xFFFFFFFFu, clip);

        indices.resize(draw.indices);
        if(std::fread(indices.data(), sizeof(indices[0]), draw.indices, file) != draw.indices ||
           *std::max_element(indices.begin(), indices.end()) >= draw.count)
            return false;
        ++indexed;
        const auto primitives = draw.type == 5 ? draw.indices - 2 : draw.indices / 3;
        return vk::RendererDrawIndexed(draw.type, primitives, vertices.data(), draw.count,
                                       sizeof(Vertex), offsetof(Vertex, Color), offsetof(Vertex, Tex),
                                       indices.data(), draw.indices, 0, 4, offsetof(Vertex, Fog), offsetof(Vertex, Secondary), clip);
    }

    bool Run()
    {
        Word magic, last;
        if(!Read(magic) || (magic != Magic && magic != StencilMagic && magic != VertexMagic && magic != LegacyMagic) ||
           !Read(last) || last > 3600 ||
           vk::RendererTargetWidth() != 640 || vk::RendererTargetHeight() != 480 ||
           !vk::RendererClear(1, 0, 1, 0))
            return false;

        legacy = magic == LegacyMagic;
        hasClip = magic == Magic;
        hasStencil = hasClip || magic == StencilMagic;
        std::vector<Word> pixels(640 * 480);
        while(frame <= last)
        {
            Op op;
            if(!Read(op))
                return false;
            if(op == Op::Present)
            {
                Word number;
                if(!Read(number) || number != frame || !vk::RendererReadMainTarget(pixels.data(), 640 * 4))
                    return false;
                for(auto& pixel : pixels)
                    pixel |= 0xFF000000;
                const auto crc = cxbx::nv2a::CaptureCrc32(pixels.data(), pixels.size() * 4);
                std::printf("frame=%u crc=0x%08X\n", frame, crc);
                Word expected;
                if(!Read(expected) || expected != crc)
                    return false;
                ++frame;
                continue;
            }

            Target target{};
            if((op != Op::Clear && op != Op::Draw) || !Read(target))
                return false;
            Word key = 0;
            if(target.width == 1280 && target.height == 960 && target.offset)
                key = scene = target.offset;
            else if(target.width != 640 || target.height != 480)
                return false;
            if(key != bound && !vk::RendererSetRenderTarget(Key(key), target.width, target.height, nullptr, Key(key)))
                return false;
            bound = key;
            vk::RendererSetViewport({ .width = float(target.width), .height = float(target.height) });
            if(op == Op::Clear)
            {
                Clear clear{};
                if(!Read(clear) || !vk::RendererClear(clear.flags, clear.color, clear.depth, clear.stencil, clear.rect, 1))
                    return false;
                ++clears;
            }
            else if(!Submit(target))
                return false;
        }

        // The reference is available only after reading back the final draw.
        Op end;
        std::vector<Word> reference(pixels.size());
        if(!draws || !resolves || !Read(end) || end != Op::End ||
           std::fread(reference.data(), 4, reference.size(), file) != reference.size() ||
           std::fgetc(file) != EOF || std::ferror(file))
            return false;
        unsigned different = 0;
        for(size_t i = 0; i < pixels.size(); ++i)
            different += pixels[i] != reference[i];
        std::printf("frames=%u draws=%u indexed=%u clears=%u resolves=%u pixels=%zu differences=%u\n",
                    frame, draws, indexed, clears, resolves, pixels.size(), different);
        std::printf("program_vertices=%u fixed_vertices=%u legacy=%u\n", programmed, fixed, unsigned(legacy));
        return different == 0;
    }
};
} // namespace

int main(int argc, char** argv)
{
    FILE* file = nullptr;
    if(argc != 2 || fopen_s(&file, argv[1], "rb"))
    {
        std::fputs("Usage: nv2a_gpu_replay trace.gpu\n", stderr);
        return 1;
    }
    HWND window = CreateWindowExW(0, L"STATIC", L"NV2A replay", WS_POPUP, 0, 0, 640, 480,
                                  nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Replay replay{};
    replay.file = file;
    bool success = false;
    try
    {
        success = window && vk::Initialize(window, true, true) && vk::RendererValid() && replay.Run();
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
    }
    if(!success)
        std::fprintf(stderr, "Replay failed at frame %u after %u draws, byte %lld\n",
                     replay.frame, replay.draws, _ftelli64(file));
    std::fclose(file);
    vk::Shutdown();
    if(window)
        DestroyWindow(window);
    return success && !vk::ValidationErrorCount() ? 0 : 1;
}
