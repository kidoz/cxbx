// Production Vulkan replay for the raw dashboard's two-target render stream.
#include "nv2a_gpu_trace.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_renderer.h"
#include "core/nv2a_capture.h"

#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <exception>
#include <vector>

namespace vk = cxbx::d3d8::vulkan;

namespace
{
using namespace cxbx::nv2a::trace;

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
        vk::RendererSetSamplerState(stage, 2, tex.filter);
        vk::RendererSetSamplerState(stage, 3, tex.filter);
        return true;
    }

    bool Submit()
    {
        Draw draw{};
        if(!Read(draw) || draw.type < 4 || draw.type > 6 || draw.count < 3 || draw.count > MaxVertices ||
           draw.indices > 65536 || (draw.indices && (draw.type != 4 || draw.indices % 3)))
            return false;
        for(unsigned i = 0; i < std::size(draw.depth); ++i)
            vk::RendererSetDepthState(i, draw.depth[i]);
        for(unsigned i = 0; i < std::size(draw.raster); ++i)
            vk::RendererSetRasterState(RasterStates[i], draw.raster[i]);
        vk::RendererSetFogColor(draw.fog);
        vk::RendererSetPixelShader(draw.shader[53] ? draw.shader : nullptr);
        for(unsigned i = 0; i < 4; ++i)
            if(!Bind(i, draw.textures[i]))
                return false;

        vertices.resize(draw.count);
        if(std::fread(vertices.data(), sizeof(Vertex), draw.count, file) != draw.count)
            return false;
        ++draws;
        if(!draw.indices)
            return vk::RendererDrawUP(draw.type, draw.type == 4 ? draw.count / 3 : draw.count - 2,
                                      vertices.data(), sizeof(Vertex), offsetof(Vertex, Color),
                                      offsetof(Vertex, Tex), 4, offsetof(Vertex, Fog), offsetof(Vertex, Secondary));

        indices.resize(draw.indices);
        if(std::fread(indices.data(), sizeof(indices[0]), draw.indices, file) != draw.indices ||
           *std::max_element(indices.begin(), indices.end()) >= draw.count)
            return false;
        ++indexed;
        return vk::RendererDrawIndexed(draw.type, draw.indices / 3, vertices.data(), draw.count,
                                       sizeof(Vertex), offsetof(Vertex, Color), offsetof(Vertex, Tex),
                                       indices.data(), draw.indices, 0, 4, offsetof(Vertex, Fog), offsetof(Vertex, Secondary));
    }

    bool Run()
    {
        Word magic, last;
        if(!Read(magic) || magic != Magic || !Read(last) || last > 3600 ||
           vk::RendererTargetWidth() != 640 || vk::RendererTargetHeight() != 480 ||
           !vk::RendererClear(1, 0, 1, 0))
            return false;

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
            vk::RendererSetViewport(0, 0, float(target.width), float(target.height));
            if(op == Op::Clear)
            {
                Clear clear{};
                if(!Read(clear) || !vk::RendererClear(clear.flags, clear.color, clear.depth, clear.stencil, clear.rect, 1))
                    return false;
                ++clears;
            }
            else if(!Submit())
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
