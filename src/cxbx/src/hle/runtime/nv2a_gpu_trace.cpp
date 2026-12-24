#include "nv2a_gpu_trace.h"
#include "core/nv2a_capture.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include <bit>
#include <charconv>
#include <cstdio>
#include <vector>

namespace cxbx::nv2a::trace
{
namespace
{
FILE* file;
Word lastFrame, scene;
VertexBatch batch;
std::vector<PgraphVertexProgramInput> program;
std::vector<PgraphFixedFunctionVertexInput> fixed;
std::uint64_t remaining = 4ull << 30u;

void Close(bool complete)
{
    if(file)
    {
        bool ok = std::fclose(file) == 0 && complete;
        file = nullptr;
        std::printf("NVGPU| trace %s frame=%u\n", ok ? "complete" : "incomplete", lastFrame);
        std::fflush(stdout);
    }
}

void Write(const void* data, size_t bytes)
{
    if(!file || !bytes)
        return;
    if(!data || bytes > remaining || std::fwrite(data, 1, bytes, file) != bytes)
        Close(false);
    else
        remaining -= bytes;
}

template <class T>
void Write(const T& value)
{
    Write(&value, sizeof(value));
}

bool Open()
{
    char path[MAX_PATH], frame[16];
    const auto length = GetEnvironmentVariableA("CXBX_NV2A_GPU_TRACE", path, sizeof(path));
    if(!length)
        return false;
    const auto size = GetEnvironmentVariableA("CXBX_NV2A_GPU_FRAME", frame, sizeof(frame));
    if(length < sizeof(path) && size && size < sizeof(frame))
    {
        const auto result = std::from_chars(frame, frame + size, lastFrame);
        if(result.ec == std::errc{} && result.ptr == frame + size && lastFrame && lastFrame <= 3600)
            fopen_s(&file, path, "wbx");
    }
    if(!file)
    {
        std::puts("NVGPU| cannot create trace, check path and frame");
        return false;
    }
    Write(Magic);
    Write(lastFrame);
    return file != nullptr;
}

void Begin(Op op, Target target)
{
    if(target.width == 1280 && target.height == 960 && target.offset)
        scene = target.offset;
    else if(target.width != 640 || target.height != 480)
        Close(false);
    Write(op);
    Write(target);
}
} // namespace

bool Active()
{
    static const bool enabled = Open();
    return enabled && file;
}

void RecordClear(Target target, const Clear& clear)
{
    Begin(Op::Clear, target);
    Write(clear);
}

VertexInputs BeginVertices(Word count, Word primitive, bool programmable, bool bakedViewport,
                           bool sampled, Word depthFormat, Word textureProgram,
                           const PgraphTransformState& transform, const PgraphRenderState& render)
{
    if(!count || count > MaxVertices)
    {
        Close(false);
        return {};
    }
    batch = { count, primitive, programmable, bakedViewport, sampled, depthFormat,
              textureProgram, 0, 0, 0, 0, render.fogEnable, render.fogMode, render.fogGenMode,
              render.fogBias, render.fogScale, transform };
    if(programmable)
        program.resize(count);
    else
        fixed.assign(count, {});
    return { batch.programmable ? program.data() : nullptr, batch.programmable ? nullptr : fixed.data() };
}

void Normalize(Word stage)
{
    batch.normalized |= 1u << stage;
}

void CenterResolve()
{
    batch.centerResolve = 1;
}

// Keep only registers differing from the default (0,0,0,1) in any lane.
// This also retains constant attributes supplied without a vertex array.
static void WriteInputs()
{
    if(!batch.programmable)
    {
        Write(batch);
        Write(fixed.data(), fixed.size() * sizeof(fixed.front()));
        return;
    }
    static std::vector<PgraphVertexComponents> packed;
    packed.clear();
    for(unsigned reg = 0; reg < PgraphVertexAttributeCount; ++reg)
    {
        const auto start = packed.size();
        bool present = false;
        for(const auto& input : program)
        {
            const auto* data = input.data() + reg * 4;
            packed.push_back({ data[0], data[1], data[2], data[3] });
            // Preserve negative zero and all non-default bit patterns.
            using Bits = std::array<Word, 4>;
            present = present || std::bit_cast<Bits>(packed.back()) != std::bit_cast<Bits>(PgraphDefaultVertexComponents);
        }
        if(present)
            batch.registerMask |= 1u << reg;
        else
            packed.resize(start);
    }
    Write(batch);
    Write(packed.data(), packed.size() * sizeof(PgraphVertexComponents));
}

void RecordDraw(Target target, const Draw& draw, const void* const* pixels,
                const Vertex* vertices, std::span<const std::uint16_t> indices)
{
    Begin(Op::Draw, target);
    Write(draw);
    for(unsigned stage = 0; stage < 4; ++stage)
    {
        const auto& tex = draw.textures[stage];
        if(!tex.offset)
            continue;
        if(!tex.Bytes() || (tex.width == 1280 && tex.height == 960 && tex.offset != scene))
        {
            std::printf("NVGPU| unsupported texture %ux%u format=%u offset=%x scene=%x\n",
                        tex.width, tex.height, tex.format, tex.offset, scene);
            Close(false);
            return;
        }
        if(tex.offset != scene)
            Write(pixels[stage], tex.Bytes());
    }
    if(draw.count > MaxVertices || draw.indices != indices.size())
        Close(false);
    if(!file || !batch.count)
    {
        Close(false);
        return;
    }
    batch.vertexCrc = CaptureCrc32(vertices, draw.count * sizeof(Vertex));
    WriteInputs();
    batch.count = 0;
    Write(indices.data(), indices.size_bytes());
}

void Present(Word frame, Word width, Word height, const void* pixels, Word crc)
{
    if(width != 640 || height != 480 || frame > lastFrame)
        Close(false);
    Write(Op::Present);
    Write(frame);
    Write(crc);
    if(frame == lastFrame)
    {
        Write(Op::End);
        Write(pixels, width * height * 4);
        Close(true);
    }
}
} // namespace cxbx::nv2a::trace
