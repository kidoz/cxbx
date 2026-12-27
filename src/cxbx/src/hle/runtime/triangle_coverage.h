// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_TRIANGLE_COVERAGE_H
#define CXBX_TRIANGLE_COVERAGE_H

namespace cxbx::nv2a
{
struct EdgeWeights
{
    double a, b, c;

    void Advance(const EdgeWeights& step)
    {
        a += step.a;
        b += step.b;
        c += step.c;
    }
};

// Both constant-color and interpolated fragments use identical edge
// arithmetic. Round to float only for the coverage test and shader inputs.
struct TriangleCoverage
{
    int minX, maxX, minY, maxY;
    EdgeWeights origin, stepX, stepY;

    template <class Shade>
    void ForEachPixel(Shade shade) const
    {
        auto row = origin;
        for(int y = minY; y < maxY; ++y)
        {
            auto pixel = row;
            for(int x = minX; x < maxX; ++x)
            {
                const auto a = static_cast<float>(pixel.a);
                const auto b = static_cast<float>(pixel.b);
                const auto c = static_cast<float>(pixel.c);
                if(!(a < -1e-4f || b < -1e-4f || c < -1e-4f))
                {
                    shade(x, y, a, b, c);
                }
                pixel.Advance(stepX);
            }
            row.Advance(stepY);
        }
    }
};
} // namespace cxbx::nv2a

#endif
