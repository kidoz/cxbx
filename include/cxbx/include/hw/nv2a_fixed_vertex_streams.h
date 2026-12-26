#pragma once

#include "nv2a_pgraph_vertex_state.h"

#include <cstring>

namespace cxbx::nv2a
{

// Borrow complete, mapped vertex streams for one indexed draw. Unusual
// formats and fragmented allocations use the component-wise fetch path.
class FixedVertexStreams
{
    struct Stream
    {
        const std::uint8_t* data = nullptr;
        std::uint32_t stride = 0;
    };

    Stream position_, normal_, color_;
    std::array<Stream, PgraphFixedFunctionTextureCount> texture_{};
    std::uint32_t first_ = 0, last_ = 0;

  public:
    template<class Resolve>
    bool Prepare(const PgraphVertexFetchPlan& plan, std::uint32_t base,
                 std::uint32_t first, std::uint32_t last, bool lighting, Resolve resolve)
    {
        *this = {};
        if(first > last)
            return false;
        const auto bind = [&](Stream& stream, unsigned attribute, unsigned type,
                              unsigned count, unsigned bytes)
        {
            const auto& fetch = plan.attributes[attribute];
            if(fetch.source != PgraphVertexFetchSource::VertexArray || !fetch.stride ||
               fetch.type != type || fetch.componentCount != count)
                return false;
            const auto end = CalculatePgraphVertexFetchOffset(fetch, last);
            if(!end.valid || std::uint64_t(base) + end.relativeByteOffset + bytes > UINT32_MAX)
                return false;
            const auto start = fetch.offset + first * fetch.stride;
            stream = { resolve(base + start, end.relativeByteOffset - start + bytes), fetch.stride };
            return stream.data != nullptr;
        };
        const auto enabled = [&](unsigned attribute)
        {
            const auto& fetch = plan.attributes[attribute];
            return fetch.stride && fetch.componentCount;
        };
        if(!bind(position_, PgraphVertexPositionAttribute, 2, 3, 12) ||
           (lighting && !bind(normal_, PgraphVertexNormalAttribute, 2, 3, 12)) ||
           (enabled(PgraphVertexDiffuseAttribute) && !bind(color_, PgraphVertexDiffuseAttribute, 0, 4, 4)))
        {
            position_ = {};
            return false;
        }
        for(unsigned i = 0; i < texture_.size(); ++i)
        {
            const unsigned attribute = PgraphVertexTexcoord0Attribute + i;
            if(enabled(attribute) && !bind(texture_[i], attribute, 2, 2, 8))
            {
                position_ = {};
                return false;
            }
        }
        first_ = first;
        last_ = last;
        return true;
    }

    bool Read(std::uint32_t index, PgraphFixedFunctionVertexInput& vertex,
              PgraphVertexComponents& normal) const
    {
        if(!position_.data || index < first_ || index > last_)
            return false;
        const auto source = [&](const Stream& stream)
        {
            return stream.data + (index - first_) * stream.stride;
        };
        vertex = {};
        std::memcpy(vertex.position.data(), source(position_), 12);
        if(normal_.data)
            std::memcpy(normal.data(), source(normal_), 12);
        if(color_.data)
            std::memcpy(&vertex.diffuseColor, source(color_), 4);
        for(unsigned i = 0; i < texture_.size(); ++i)
            if(texture_[i].data)
                std::memcpy(vertex.textureCoordinates[i].data(), source(texture_[i]), 8);
        return true;
    }
};

} // namespace cxbx::nv2a
