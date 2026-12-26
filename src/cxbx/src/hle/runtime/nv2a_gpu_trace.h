#pragma once

#include "../d3d8/host_backend.h"
#include "hw/nv2a_pgraph_render_state.h"
#include "hw/nv2a_pgraph_transform_state.h"
#include "hw/nv2a_pgraph_vertex_state.h"

#include <cstdint>
#include <span>

namespace cxbx::nv2a::trace
{
// Local, little-endian trace. No host pointers on disk.
// Scene textures reference the preceding render target by guest offset.
using Word = std::uint32_t;
using Vertex = d3d8::RawRasterVertex;
constexpr Word LegacyMagic = 0x32555047; // GPU2, packed raster vertices
constexpr Word VertexMagic = 0x33555047; // GPU3, vertex inputs
constexpr Word StencilMagic = 0x34555047; // GPU4, stencil and updated fog
constexpr Word Magic = 0x35555047;        // GPU5, surface clip rectangle
constexpr Word MaxVertices = 262144;
constexpr Word RasterStates[] = { 15, 24, 25, 27, 19, 20, 22, 72, 168, 171 };
enum class Op : Word
{
    Clear,
    Draw,
    Present,
    End
};
struct Target
{
    Word offset, width, height;
};
struct Clear
{
    Word flags, color;
    float depth;
    Word stencil;
    int rect[4];
};
struct Texture
{
    Word offset, width, height, format, address, filter;

    Word Pitch() const
    {
        if(width > 4096 || height > 4096 || !width || !height)
            return 0;
        switch(format)
        {
            case 21: return width * 4;
            case 0x31545844: return ((width + 3) / 4) * 8;
            case 0x33545844:
            case 0x35545844: return ((width + 3) / 4) * 16;
            default: return 0;
        }
    }
    Word Bytes() const { return Pitch() * (format == 21 ? height : (height + 3) / 4); }
};
struct Draw
{
    Word type, count, indices;
    Word depth[3], raster[10], fog, shader[60];
    Texture textures[4];
    Word stencil[8]; // D3DRS_STENCILENABLE through D3DRS_STENCILWRITEMASK
    int clip[4]; // target coordinates, right and bottom exclusive
};
static_assert(sizeof(Vertex) == 92 && sizeof(Draw) == 452 && sizeof(Clear) == 32);

struct VertexBatch
{
    Word count, primitive, programmable, bakedViewport, sampled, depthFormat;
    Word textureProgram, normalized, centerResolve, registerMask, vertexCrc;
    Word fogEnable, fogMode, fogGenMode;
    float fogBias, fogScale;
    PgraphTransformState transform;
};
static_assert(sizeof(VertexBatch) == 5428 && sizeof(PgraphFixedFunctionVertexInput) == 84);

// Each worker fills its own range between BeginVertices and RecordDraw.
struct VertexInputs
{
    PgraphVertexProgramInput* program;
    PgraphFixedFunctionVertexInput* fixed;
};
VertexInputs BeginVertices(Word count, Word primitive, bool programmable, bool bakedViewport,
                           bool sampled, Word depthFormat, Word textureProgram,
                           const PgraphTransformState& transform, const PgraphRenderState& render);
void Normalize(Word stage);
void CenterResolve();

bool Active();
void RecordClear(Target target, const Clear& clear);
void RecordDraw(Target target, const Draw& draw, const void* const* pixels,
                const Vertex* vertices, std::span<const std::uint16_t> indices);
void Present(Word frame, Word width, Word height, const void* pixels, Word crc);
} // namespace cxbx::nv2a::trace
