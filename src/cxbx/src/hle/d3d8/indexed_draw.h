#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace cxbx::d3d8
{
// Share topology conversion and the indexed vertex range between bound
// and user-pointer submissions. The caller owns both spans through submit.
struct IndexedDraw
{
    std::span<const std::uint16_t> indices;
    unsigned vertexCount = 0;
    unsigned primitiveCount = 0;

    bool Prepare(std::span<const std::uint16_t> source, bool quads, unsigned primitives,
                 std::span<std::uint16_t> scratch)
    {
        if(source.empty())
        {
            return false;
        }
        if(quads)
        {
            if(source.size() % 4 != 0 || source.size() / 4 > scratch.size() / 6)
            {
                return false;
            }
            constexpr unsigned order[] = { 0, 1, 2, 0, 2, 3 };
            unsigned written = 0;
            for(std::size_t base = 0; base < source.size(); base += 4)
            {
                for(const unsigned corner : order)
                {
                    scratch[written++] = source[base + corner];
                }
            }
            indices = scratch.first(written);
            primitiveCount = written / 3;
        }
        else
        {
            indices = source;
            primitiveCount = primitives;
        }
        vertexCount = 1u + *std::max_element(source.begin(), source.end());
        return true;
    }

    bool Fits(unsigned base, unsigned capacity) const
    {
        return vertexCount != 0 && base < capacity && vertexCount <= capacity - base;
    }
};
} // namespace cxbx::d3d8
