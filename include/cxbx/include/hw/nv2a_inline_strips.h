#pragma once

#include "nv2a_pgraph_draw_state.h"
#include "nv2a_pgraph_render_state.h"
#include "nv2a_pgraph_vertex_submission_state.h"

#include <algorithm>
#include <span>

namespace cxbx::nv2a
{
// Join independent DRAW_ARRAYS strips without copying vertex attributes.
// The first face defines the batch. An extra duplicate reverses the next
// strip when its cull face differs, while keeping all bridge triangles flat.
class ArrayStrips
{
    std::array<std::uint32_t, 512> indices_;
    std::size_t size_ = 0;
    unsigned channel_ = 0;
    unsigned face_ = 0;

  public:
    [[nodiscard]] std::span<const std::uint32_t> Indices() const { return { indices_.data(), size_ }; }
    [[nodiscard]] unsigned Face() const { return face_; }
    void Clear() { size_ = 0; }

    [[nodiscard]] bool Continues(unsigned channel, unsigned method, unsigned data) const
    {
        return channel == channel_ &&
               (method == PgraphDrawMethod::DrawArrays ||
                (method == PgraphDrawMethod::SetBeginEnd && (data == 6 || !data)) ||
                (method == PgraphRenderStateMethod::SetCullFaceEnable && data == 1) ||
                (method == PgraphRenderStateMethod::SetCullFace && (data == 0x404 || data == 0x405)));
    }

    [[nodiscard]] bool Append(unsigned channel, unsigned first, unsigned count, unsigned face)
    {
        const auto bridge = size_ ? 2 + ((size_ & 1u) ^ (face != face_)) : 0;
        if((face != 0x404 && face != 0x405) || (size_ && channel != channel_) ||
           count < 3 || count > 256 || first > 65536 - count || size_ + bridge + count > indices_.size())
        {
            return false;
        }
        if(!size_)
        {
            channel_ = channel;
            face_ = face;
        }
        else
        {
            indices_[size_] = indices_[size_ - 1];
            ++size_;
            for(unsigned i = 1; i < bridge; ++i)
            {
                indices_[size_++] = first;
            }
        }
        for(unsigned i = 0; i < count; ++i)
        {
            indices_[size_++] = first + i;
        }
        return true;
    }
};

// Independent XYZ strips can share a draw while all other state is fixed.
// Duplicate endpoints produce zero-area triangles. One extra duplicate
// after an odd strip restores the winding of the next first triangle.
class InlineStrips
{
    static constexpr unsigned Components = 3;
    std::array<std::uint32_t, 128 * Components> words_;
    std::size_t size_ = 0;
    unsigned channel_ = 0;

  public:
    [[nodiscard]] std::span<const std::uint32_t> Words() const { return { words_.data(), size_ }; }
    void Clear() { size_ = 0; }

    [[nodiscard]] bool Continues(unsigned channel, unsigned method, unsigned data) const
    {
        return channel == channel_ &&
               (method == PgraphVertexSubmissionMethod::InlineArray ||
                (method == PgraphDrawMethod::SetBeginEnd && (data == 6 || !data)));
    }

    [[nodiscard]] bool Append(unsigned channel, std::span<const std::uint32_t> strip)
    {
        const auto bridge = size_ ? (2 + (size_ / Components) % 2) * Components : 0;
        if(strip.size() < 3 * Components || strip.size() % Components ||
           (size_ && channel != channel_) || size_ + bridge + strip.size() > words_.size())
            return false;
        channel_ = channel;
        if(bridge)
        {
            std::copy_n(words_.data() + size_ - Components, Components, words_.data() + size_);
            size_ += Components;
            for(unsigned i = Components; i < bridge; i += Components)
            {
                std::copy_n(strip.data(), Components, words_.data() + size_);
                size_ += Components;
            }
        }
        std::copy(strip.begin(), strip.end(), words_.data() + size_);
        size_ += strip.size();
        return true;
    }
};
} // namespace cxbx::nv2a
