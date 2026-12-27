// SPDX-License-Identifier: MIT
#pragma once

#include "../d3d8/host_backend.h"

#include <cmath>
#include <span>

namespace cxbx::runtime
{
// On the waterfront, some particles change the blend mode but inherit
// disabled texturing or the preceding square flash/trail texture. Their
// UVs select one cell of an 8 by 4 animation. Omit only these unresolved
// quads until the missing texture binding can be reconstructed.
inline bool UnresolvedWaterfrontParticle(std::span<const d3d8::RawRasterVertex, 6> quad,
                                         unsigned program, unsigned format)
{
    // Match the observed 128x128 DXT1 and 256x256 P8 descriptors.
    // In particular, keep the 256x128 DXT5 particle sheet.
    if(program != 0 && (program != 1 || (format != 0x07710C29 && format != 0x08810B29)))
        return false;

    // The guest quad is expanded to two triangles (012, 023).
    const auto& a = quad[0];
    const auto& b = quad[1];
    const auto& c = quad[2];
    const auto& d = quad[5];
    if(a.Color != 0x80808080 || b.Color != a.Color || c.Color != a.Color || d.Color != a.Color ||
       a.Rhw != 1 || b.Rhw != 1 || c.Rhw != 1 || d.Rhw != 1 ||
       a.Y != b.Y || b.X != c.X || c.Y != d.Y || d.X != a.X ||
       a.Z != b.Z || a.Z != c.Z || a.Z != d.Z)
        return false;

    const auto& uv = a.Tex[0];
    const float width = std::abs(b.X - a.X);
    const float height = std::abs(c.Y - a.Y);
    // Measured in the vertically supersampled scene. Dust uses the
    // same UV grid but has a height/width ratio near 1.78.
    constexpr float particleAspect = 1.186f;
    return width > 0 && std::abs(height - particleAspect * width) < 0.002f * width &&
           b.Tex[0][0] == uv[0] + 0.125f && b.Tex[0][1] == uv[1] &&
           c.Tex[0][0] == b.Tex[0][0] && c.Tex[0][1] == uv[1] + 0.25f &&
           d.Tex[0][0] == uv[0] && d.Tex[0][1] == c.Tex[0][1];
}
} // namespace cxbx::runtime
