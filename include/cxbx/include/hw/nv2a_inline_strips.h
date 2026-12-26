#pragma once

#include "nv2a_pgraph_draw_state.h"
#include "nv2a_pgraph_vertex_submission_state.h"

#include <algorithm>
#include <span>

namespace cxbx::nv2a
{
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
