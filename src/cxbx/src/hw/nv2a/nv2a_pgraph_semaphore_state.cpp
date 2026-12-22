#include "hw/nv2a_pgraph_semaphore_state.h"

namespace cxbx::nv2a
{

std::optional<PgraphReport> ApplyPgraphReportMethod(
    PgraphReportState& state, std::uint32_t method, std::uint32_t data) noexcept
{
    switch(method & 0x1FFCu)
    {
        case 0x01A8u: // SET_CONTEXT_DMA_REPORT
            state.contextDma = data;
            break;
        case 0x17C8u: // CLEAR_REPORT_VALUE
            if(data == 1u)
            {
                state.zPassCount = 0;
            }
            break;
        case 0x17CCu: // SET_ZPASS_PIXEL_COUNT_ENABLE
            state.counting = (data & 1u) != 0;
            break;
        case 0x17D0u: // GET_REPORT
            // The XDK retains address bits 25..27 in the full RAM DMA
            // window and sets bit 24 to request the Z-pass count.
            if((data & 0xF1000000u) == 0x01000000u)
            {
                return PgraphReport{ state.contextDma, data & 0x0EFFFFFFu, state.zPassCount };
            }
            break;
    }
    return std::nullopt;
}

PgraphSemaphoreStep ApplyPgraphSemaphoreMethod(
    PgraphSemaphoreState& state, std::uint32_t method,
    std::uint32_t data) noexcept
{
    method &= 0x1FFCu;
    switch(method)
    {
        case PgraphSemaphoreMethod::SetContextDmaSemaphore:
            state.contextDmaSemaphore = data;
            return {
                PgraphSemaphoreStepKind::State,
                {},
            };
        case PgraphSemaphoreMethod::SetSemaphoreOffset:
            state.offset = data;
            return {
                PgraphSemaphoreStepKind::State,
                {},
            };
        case PgraphSemaphoreMethod::BackendWriteSemaphoreRelease:
            return {
                PgraphSemaphoreStepKind::Release,
                {
                    state.contextDmaSemaphore,
                    state.offset,
                    data,
                },
            };
        default:
            return {};
    }
}

} // namespace cxbx::nv2a
