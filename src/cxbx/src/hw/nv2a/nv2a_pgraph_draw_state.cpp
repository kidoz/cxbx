#include "hw/nv2a_pgraph_draw_state.h"

namespace cxbx::nv2a
{

namespace
{

void AppendElementIndex(
    PgraphDrawState& state, std::uint32_t index) noexcept
{
    if(state.elementIndexCount < state.elementIndices.size())
    {
        state.elementIndices[state.elementIndexCount++] = index;
    }
}

} // namespace

void AppendPackedIndices(PgraphDrawState& state,
                         std::span<const std::uint32_t> words) noexcept
{
    for(const auto word : words)
    {
        AppendElementIndex(state, word & 0xFFFFu);
        AppendElementIndex(state, word >> 16u);
    }
}

PgraphDrawStep ApplyPgraphDrawMethod(
    PgraphDrawState& state, std::uint32_t method,
    std::uint32_t data) noexcept
{
    method &= 0x1FFCu;
    switch(method)
    {
        case PgraphDrawMethod::SetBeginEnd:
        {
            state.collectingTriangles = false;
            if(data != 0)
            {
                state.beginOp = data;
                state.elementIndexCount = 0;
                return { PgraphDrawStepKind::State, {} };
            }

            const PgraphDrawAction action = {
                state.elementIndexCount >= 3
                    ? PgraphDrawActionKind::Indexed
                    : PgraphDrawActionKind::None,
                state.beginOp,
                0,
                state.elementIndexCount,
            };
            state.beginOp = 0;
            state.elementIndexCount = 0;
            return { PgraphDrawStepKind::End, action };
        }
        case PgraphDrawMethod::ArrayElement16:
            AppendPackedIndices(state, { &data, 1 });
            return { PgraphDrawStepKind::State, {} };
        case PgraphDrawMethod::ArrayElement32:
            AppendElementIndex(state, data);
            return { PgraphDrawStepKind::State, {} };
        case PgraphDrawMethod::DrawArrays:
        {
            const auto first = data & 0x00FFFFFFu;
            const auto count = (data >> 24u) + 1u;
            // DRAW_ARRAYS is limited to 256 vertices. A triangle can
            // straddle two packets, even with nonconsecutive start indices.
            // Preserve the rest of that list until END like ARRAY_ELEMENT.
            if(state.beginOp == 5u && (state.collectingTriangles || count % 3u != 0))
            {
                state.collectingTriangles = true;
                for(std::uint32_t i = 0; i < count; ++i)
                {
                    AppendElementIndex(state, first + i);
                }
                return { PgraphDrawStepKind::State, {} };
            }
            return {
                PgraphDrawStepKind::Draw,
                {
                    PgraphDrawActionKind::Direct,
                    state.beginOp,
                    first,
                    count,
                },
            };
        }
        default:
            return {};
    }
}

} // namespace cxbx::nv2a
