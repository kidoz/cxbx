// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_RASTER_VERTICES_H
#define CXBX_RASTER_VERTICES_H

#include "nv2a_gpu_vertex.h"
#include "hw/nv2a_pgraph_texture_state.h"
#include <array>
#include <vector>

struct EmuNv2aRasterVertexStorage
{
    std::vector<float> X, Y, Z, W, Fog;
    std::array<std::vector<float>, cxbx::nv2a::PgraphTextureStageCount> TextureU;
    std::array<std::vector<float>, cxbx::nv2a::PgraphTextureStageCount> TextureV;
    std::array<std::vector<float>, cxbx::nv2a::PgraphTextureStageCount> TextureR;
    std::array<std::vector<float>, cxbx::nv2a::PgraphTextureStageCount> TextureQ;
    std::array<std::vector<float>, cxbx::nv2a::PgraphTextureStageCount> TextureInverseW;
    std::vector<unsigned long> DiffuseColor, SecondaryColor;

    // Inline arrays can span many packets in a single BEGIN/END. Grow
    // before lending pointers to the workers and retain the high-water size.
    void EnsureSize(std::size_t Count)
    {
        if(Count <= X.size())
        {
            return;
        }
        Y.resize(Count);
        Z.resize(Count);
        W.resize(Count);
        Fog.resize(Count);
        DiffuseColor.resize(Count);
        SecondaryColor.resize(Count);
        for(unsigned long Stage = 0; Stage < cxbx::nv2a::PgraphTextureStageCount; ++Stage)
        {
            TextureU[Stage].resize(Count);
            TextureV[Stage].resize(Count);
            TextureR[Stage].resize(Count);
            TextureQ[Stage].resize(Count);
            TextureInverseW[Stage].resize(Count);
        }
        X.resize(Count);
    }

    void Commit(
        std::size_t Index,
        const EmuNv2aRasterVertex& Vertex,
        const EmuNv2aRasterTextureProjection& TextureProjection)
    {
        W[Index] = Vertex.Position[3];
        Fog[Index] = Vertex.Fog;
        X[Index] = Vertex.Position[0];
        Y[Index] = Vertex.Position[1];
        Z[Index] = Vertex.Position[2];
        for(unsigned long Stage = 0; Stage < cxbx::nv2a::PgraphTextureStageCount; ++Stage)
        {
            TextureU[Stage][Index] =
                TextureProjection.Stages[Stage].u;
            TextureV[Stage][Index] =
                TextureProjection.Stages[Stage].v;
            TextureR[Stage][Index] = Vertex.TextureR[Stage];
            TextureQ[Stage][Index] = Vertex.TextureQ[Stage];
            TextureInverseW[Stage][Index] =
                TextureProjection
                    .Stages[Stage]
                    .interpolationWeight;
        }
        DiffuseColor[Index] = Vertex.DiffuseColor;
        SecondaryColor[Index] = Vertex.SecondaryColor;
    }

    void Copy(unsigned long To, unsigned long From)
    {
        X[To] = X[From];
        Y[To] = Y[From];
        Z[To] = Z[From];
        W[To] = W[From];
        Fog[To] = Fog[From];
        DiffuseColor[To] = DiffuseColor[From];
        SecondaryColor[To] = SecondaryColor[From];
        for(unsigned long Stage = 0; Stage < cxbx::nv2a::PgraphTextureStageCount; ++Stage)
        {
            TextureU[Stage][To] = TextureU[Stage][From];
            TextureV[Stage][To] = TextureV[Stage][From];
            TextureR[Stage][To] = TextureR[Stage][From];
            TextureQ[Stage][To] = TextureQ[Stage][From];
            TextureInverseW[Stage][To] = TextureInverseW[Stage][From];
        }
    }
};

#endif
