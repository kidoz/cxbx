// SPDX-License-Identifier: MIT
#pragma once

#include "hw/nv2a_pgraph_combiner_state.h"
#include "hw/nv2a_pgraph_draw_state.h"
#include "hw/nv2a_pgraph_render_state.h"
#include "hw/nv2a_pgraph_surface.h"
#include "hw/nv2a_pgraph_texture_state.h"
#include "hw/nv2a_pgraph_transform_state.h"
#include "hw/nv2a_pgraph_vertex_submission_state.h"

#include <functional>
#include <span>

namespace cxbx::nv2a
{
// Synchronous Kelvin execution. A mapping is valid only for the current
// submission and ends at the earlier of the DMA limit and allocation end.
class SoftwareRenderer
{
  public:
    using Word = std::uint32_t;
    using Bytes = std::span<std::uint8_t>;
    using Map = std::function<Bytes(Word instance, Word offset)>;
    explicit SoftwareRenderer(Map resolve);
    void Method(Word method, Word data);

  private:
    Map map;
    PgraphSurfaceState surface;
    PgraphRenderState render;
    PgraphVertexState arrays;
    PgraphVertexSubmissionState batch;
    PgraphTransformState transform;
    PgraphTextureState textures;
    PgraphCombinerState combiner;
    PgraphDrawState draws;
    struct Target;
    struct Vertex;
    Target Bind() const;
    void Clear(Word flags);
    bool Fetch(Vertex& result, const PgraphVertexFetchPlan& plan, Word index, std::span<const std::uint8_t> inlined) const;
    void Draw(const PgraphDrawAction& action, const PgraphVertexFetchPlan& plan, std::span<const std::uint8_t> inlined = {});
    void Triangle(const Target& target, const Vertex& a, const Vertex& b, const Vertex& c) const;
};
} // namespace cxbx::nv2a
