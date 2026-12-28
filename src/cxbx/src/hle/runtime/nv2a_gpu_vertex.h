#pragma once

// Shared vertex output conversion for live draws and offline GPU replay.
#include "../d3d8/host_backend.h"
#include "core/nv2a_raster.h"
#include "core/vertex_shader_translator.h"
#include "hw/nv2a_pgraph_render_state.h"
#include "hw/nv2a_pgraph_transform_state.h"
#include "hw/nv2a_pgraph_vertex_state.h"

#include <algorithm>

inline std::uint32_t EmuNv2aClampByte(float v)
{
    if(!(v > 0.0f)) return 0;
    if(v >= 255.0f) return 255;
    return (std::uint32_t)(v + 0.5f);
}

struct EmuNv2aRasterVertex
{
    cxbx::nv2a::PgraphVertexComponents Position =
        cxbx::nv2a::PgraphDefaultVertexComponents;
    cxbx::nv2a::PgraphVertexComponents HomogeneousPosition =
        cxbx::nv2a::PgraphDefaultVertexComponents;
    std::array<float, cxbx::nv2a::PgraphFixedFunctionTextureCount> TextureU{};
    std::array<float, cxbx::nv2a::PgraphFixedFunctionTextureCount> TextureV{};
    std::array<float, cxbx::nv2a::PgraphFixedFunctionTextureCount> TextureR{};
    std::array<float, cxbx::nv2a::PgraphFixedFunctionTextureCount> TextureQ{};
    float InverseW = 1.0f;
    float Fog = 0.0f;
    std::uint32_t DiffuseColor = 0xFFFFFFFF;
    std::uint32_t SecondaryColor = 0;
};

inline EmuNv2aRasterVertex
EmuNv2aBuildVertexProgramRasterVertex(
    const XTL::VshDiagnostics::VertexShaderOutput& VertexProgram, bool DefaultDiffuseToWhite,
    const cxbx::nv2a::PgraphRenderState& render)
{
    EmuNv2aRasterVertex Result{};
    // Vertex-program output is screen space: Kelvin folds the viewport
    // transform into the program's own composite-matrix constants (the XDK
    // D3D8 driver's generated programs do exactly this, and nxdk's pbkit
    // samples upload a viewport matrix as constants without ever touching the
    // viewport registers). The NV2A viewport scale/offset registers apply to
    // the fixed-function path only; xemu's hardware-faithful epilogue
    // likewise rescales oPos by the surface size and never reads them. Do not
    // transform programmable output again -- doing so pushed every draw
    // thousands of pixels off-surface.
    const float W = VertexProgram.position[3];
    const bool DegenerateW = !(W > 1e-6f || W < -1e-6f);
    Result.Position[0] = VertexProgram.position[0];
    Result.Position[1] = VertexProgram.position[1];
    Result.Position[2] = VertexProgram.position[2];
    std::copy_n(VertexProgram.position, 4, Result.HomogeneousPosition.begin());
    Result.InverseW = DegenerateW ? 1.0f : 1.0f / W;
    // The rasterizer's homogeneous-w guard rejects primitives at or behind
    // the camera plane; a degenerate w (2D overlays submit rhw = 0) becomes a
    // neutral w so the primitive still rasterizes.
    Result.Position[3] =
        cxbx::nv2a::NeutralizeDegenerateScreenSpaceW(W);
    // Keep the programmable path's existing planar approximation. It
    // does not supply a fixed-function model-view position.
    if(!render.fogEnable)
        Result.Fog = 1.0f;
    else if(render.fogGenMode == 0u)
    {
        const auto& output = VertexProgram.raster;
        Result.Fog = XTL::VshDiagnostics::SelectRasterOutput(output.fog, output.fogWriteMask, 1.0f);
    }
    else if(render.fogGenMode == 2u)
        Result.Fog = cxbx::nv2a::DistanceFogFactor(render, Result.Position[3]);
    const auto& Colors = VertexProgram.colors;
    Result.DiffuseColor = (EmuNv2aClampByte(Colors[3] * 255.0f) << 24u) |
                          (EmuNv2aClampByte(Colors[0] * 255.0f) << 16u) |
                          (EmuNv2aClampByte(Colors[1] * 255.0f) << 8u) |
                          EmuNv2aClampByte(Colors[2] * 255.0f);
    if(DefaultDiffuseToWhite && Result.DiffuseColor == 0xFF000000)
    {
        // XDK passthrough programs often leave oD0 unwritten because
        // their combiner selects texture registers directly.
        Result.DiffuseColor = 0xFFFFFFFF;
    }
    Result.SecondaryColor = (EmuNv2aClampByte(Colors[7] * 255.0f) << 24) |
                            (EmuNv2aClampByte(Colors[4] * 255.0f) << 16) |
                            (EmuNv2aClampByte(Colors[5] * 255.0f) << 8) |
                            EmuNv2aClampByte(Colors[6] * 255.0f);
    for(std::uint32_t Stage = 0; Stage < cxbx::nv2a::PgraphFixedFunctionTextureCount; ++Stage)
    {
        const std::uint32_t FirstComponent =
            Stage *
            cxbx::nv2a::PgraphVertexAttributeComponentCount;
        Result.TextureU[Stage] =
            VertexProgram.texCoords[FirstComponent];
        Result.TextureV[Stage] =
            VertexProgram.texCoords[FirstComponent + 1];
        Result.TextureR[Stage] =
            VertexProgram.texCoords[FirstComponent + 2];
        Result.TextureQ[Stage] =
            VertexProgram.texCoords[FirstComponent + 3];
    }
    return Result;
}

inline EmuNv2aRasterVertex
EmuNv2aBuildFixedFunctionRasterVertex(
    const cxbx::nv2a::PgraphFixedFunctionVertexInput& Input,
    const cxbx::nv2a::PgraphTransformState& TransformState, bool bakedViewport,
    const cxbx::nv2a::PgraphRenderState& render)
{
    const cxbx::nv2a::PgraphFixedFunctionTransformInput
        TransformInput{ Input.position, bakedViewport };
    const cxbx::nv2a::PgraphFixedFunctionTransformResult Transform =
        cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            TransformState, TransformInput);

    EmuNv2aRasterVertex Result{};
    Result.Position[0] = Transform.screenPosition[0];
    Result.Position[1] = Transform.screenPosition[1];
    Result.Position[2] = Transform.screenPosition[2];
    Result.Position[3] = Transform.homogeneousPosition[3];
    Result.HomogeneousPosition = Transform.homogeneousPosition;
    Result.InverseW = Transform.inverseW;
    const float distance = render.fogEnable && render.fogGenMode == 1u
        ? cxbx::nv2a::PgraphRadialFogDistance(TransformState, Input.position)
        : Result.Position[3];
    Result.Fog = cxbx::nv2a::DistanceFogFactor(render, distance);
    Result.DiffuseColor = Input.diffuseColor;
    for(std::uint32_t Stage = 0; Stage < cxbx::nv2a::PgraphFixedFunctionTextureCount; ++Stage)
    {
        Result.TextureU[Stage] =
            Input.textureCoordinates[Stage][0];
        Result.TextureV[Stage] =
            Input.textureCoordinates[Stage][1];
        Result.TextureR[Stage] =
            Input.textureCoordinates[Stage][2];
        Result.TextureQ[Stage] =
            Input.textureCoordinates[Stage][3];
    }
    return Result;
}

using EmuNv2aTextureModes =
    std::array<std::uint32_t, cxbx::nv2a::PgraphFixedFunctionTextureCount>;

struct EmuNv2aRasterTextureProjection
{
    std::array<
        cxbx::nv2a::ProjectedTextureCoordinates,
        cxbx::nv2a::PgraphFixedFunctionTextureCount>
        Stages{};
};

inline EmuNv2aRasterTextureProjection
EmuNv2aProjectRasterVertexTextures(
    const EmuNv2aRasterVertex& Vertex,
    const EmuNv2aTextureModes& TextureModes)
{
    EmuNv2aRasterTextureProjection Result{};
    for(std::uint32_t Stage = 0; Stage < cxbx::nv2a::PgraphFixedFunctionTextureCount; ++Stage)
    {
        if(TextureModes[Stage] == 1u)
        {
            Result.Stages[Stage] =
                cxbx::nv2a::ProjectTexture2D(
                    Vertex.TextureU[Stage],
                    Vertex.TextureV[Stage],
                    Vertex.TextureQ[Stage],
                    Vertex.InverseW);
        }
        else
        {
            Result.Stages[Stage] = {
                Vertex.TextureU[Stage],
                Vertex.TextureV[Stage],
                Vertex.InverseW
            };
        }
    }
    return Result;
}

// Sprite coordinates come from the rasterizer. Reuse the otherwise
// unused third component of stage 3 for the diameter, keeping the raw
// vertex stride and all triangle captures unchanged.
inline constexpr unsigned EmuNv2aSpriteSizeOffset = offsetof(cxbx::d3d8::RawRasterVertex, Tex[3][2]);

inline void EmuNv2aPackSpriteSize(cxbx::d3d8::RawRasterVertex& vertex,
                                  const XTL::VshDiagnostics::RasterOutputs& raster)
{
    vertex.Tex[3][2] = XTL::VshDiagnostics::ClampPointSize(
        XTL::VshDiagnostics::SelectRasterOutput(raster.pointSize, raster.pointSizeWriteMask, 1.0f),
        1.0f, 64.0f);
}

inline void EmuNv2aPackPosition(cxbx::d3d8::RawRasterVertex& V, const cxbx::nv2a::PgraphVertexComponents& Position, std::uint32_t DepthFormat, float fog)
{
    const auto& [X, Y, Z, W] = Position;
    V.X = X - 0.5f;
    V.Y = Y - 0.5f;
    // Preserve out-of-range depth for clipping triangles crossing the near or far plane.
    V.Z = Z / (DepthFormat == 1 ? 65535.0f : 16777215.0f);
    V.Rhw = 1.0f / W;
    V.Fog = fog;
}
