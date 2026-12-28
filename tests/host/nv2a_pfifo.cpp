#include "hw/nv2a_pfifo.h"

#include <cstdio>
#include <cstdint>

namespace
{

bool ExpectEqual(std::uint32_t actual, std::uint32_t expected,
                 const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected 0x%08X, got 0x%08X\n", message,
                 expected, actual);
    return false;
}

bool ExpectKind(cxbx::nv2a::PfifoPusherStepKind actual,
                cxbx::nv2a::PfifoPusherStepKind expected,
                const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: unexpected step kind\n", message);
    return false;
}

} // namespace

int main() noexcept
{
    using cxbx::nv2a::PfifoInsertedCallbackState;
    using cxbx::nv2a::PfifoPusherError;
    using cxbx::nv2a::PfifoPusherState;
    using cxbx::nv2a::PfifoPusherStepKind;

    PfifoPusherState scalar{ 0x1000, 0, 0, 0x2001 };
    static_cast<void>(StepPfifoPusher(scalar, 0x40107818));
    static_cast<void>(StepPfifoPusher(scalar, 1));
    auto bulk = scalar;
    if(ConsumePfifoIncreasingWords(bulk, 3) != 0 ||
       ConsumePfifoRepeatedWords(bulk, 2) != 0 ||
       ConsumePfifoRepeatedWords(bulk, 3) != 3)
    {
        return 1;
    }
    for(std::uint32_t value = 2; value <= 4; ++value)
    {
        static_cast<void>(StepPfifoPusher(scalar, value));
    }
    if(!ExpectEqual(bulk.get, scalar.get, "bulk GET") ||
       !ExpectEqual(bulk.methodState, scalar.methodState, "bulk method") ||
       !ExpectEqual(bulk.dataCount, scalar.dataCount, "bulk DCOUNT") ||
       !ExpectEqual(bulk.subroutine, scalar.subroutine, "bulk subroutine"))
    {
        return 1;
    }
    static_cast<void>(StepPfifoPusher(bulk, 0x00106B80));
    static_cast<void>(StepPfifoPusher(bulk, 1));
    scalar = bulk;
    if(ConsumePfifoIncreasingWords(bulk, 2) != 0 ||
       ConsumePfifoIncreasingWords(bulk, 3) != 3)
    {
        return 1;
    }
    for(std::uint32_t value = 2; value <= 4; ++value)
    {
        static_cast<void>(StepPfifoPusher(scalar, value));
    }
    if(!ExpectEqual(bulk.get, scalar.get, "constant GET") ||
       !ExpectEqual(bulk.methodState, scalar.methodState, "constant method") ||
       !ExpectEqual(bulk.dataCount, scalar.dataCount, "constant DCOUNT") ||
       !ExpectEqual(bulk.subroutine, scalar.subroutine, "constant subroutine"))
    {
        return 1;
    }
    static_cast<void>(StepPfifoPusher(bulk, 0x00107818));
    if(ConsumePfifoRepeatedWords(bulk, 4) != 0)
    {
        return 1;
    }

    if(!cxbx::nv2a::IsPfifoDmaWordInRange(0, 3) ||
       !cxbx::nv2a::IsPfifoDmaWordInRange(4, 7) ||
       cxbx::nv2a::IsPfifoDmaWordInRange(4, 6) ||
       cxbx::nv2a::IsPfifoDmaWordInRange(8, 7))
    {
        std::fputs("PFIFO DMA word range validation is invalid\n", stderr);
        return 1;
    }

    {
        cxbx::nv2a::PfifoSecondaryBuffer ring{ 0x1000, 0x2000 };
        if(!ExpectEqual(ring.Jump(0x2ffc, 0x1000), 0x1000, "ring wrap") ||
           !ExpectEqual(ring.Jump(0x1020, 0x4000), 0x4000, "secondary entry") ||
           !ExpectEqual(ring.Jump(0x4070, 0x4100), 0x4100, "secondary internal jump") ||
           !ExpectEqual(ring.Jump(0x41fc, 0x1024), 0x1024, "first return") ||
           !ExpectEqual(ring.Jump(0x2060, 0x4000), 0x4000, "secondary reuse") ||
           !ExpectEqual(ring.Jump(0x41fc, 0x1024), 0x2064, "reused return") ||
           !ExpectEqual(ring.Jump(0x5000, 0x1024), 0x1024, "standalone jump"))
            return 1;
    }

    // The guest submitted through the end of the ring and advanced PUT
    // to the first word after the jump target. Both sides must execute.
    {
        constexpr std::uint32_t base = 0x02561000;
        constexpr std::uint32_t bytes = 0x80000;
        constexpr std::uint32_t tail = base + bytes - 12;
        PfifoPusherState ring{};
        ring.get = cxbx::nv2a::PfifoRingStart(tail, base, bytes);
        if(!ExpectEqual(cxbx::nv2a::PfifoRingStart(0, base, bytes), base, "initial GET") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(base + bytes, base, bytes), base, "stale GET") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(0, base, bytes, base + 0x2000), base + 0x2000, "suballocated ring") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(base - 4, base, bytes, base + 0x2000), base + 0x2000, "new heap") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(tail, base, bytes, base + 0x2000), tail, "wrapped suballocated ring") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(0, base, bytes, base + 4), base, "unaligned kickoff") ||
           !ExpectEqual(cxbx::nv2a::PfifoRingStart(0, base, bytes, base + bytes), base, "outside heap") ||
           !ExpectEqual(ring.get, tail, "pending ring tail") ||
           !ExpectKind(cxbx::nv2a::StepPfifoPusher(ring, 0x00041818u).kind,
                       PfifoPusherStepKind::Header, "tail header") ||
           !ExpectKind(cxbx::nv2a::StepPfifoPusher(ring, 0xAABBCCDDu).kind,
                       PfifoPusherStepKind::Method, "tail data") ||
           !ExpectKind(cxbx::nv2a::StepPfifoPusher(ring, base | 1u).kind,
                       PfifoPusherStepKind::Jump, "wrap jump") ||
           !ExpectEqual(ring.get, base, "wrapped GET") ||
           !ExpectKind(cxbx::nv2a::StepPfifoPusher(ring, 0).kind,
                       PfifoPusherStepKind::Header, "ring head") ||
           !ExpectEqual(ring.get, base + 4, "caught up to PUT"))
        {
            return 1;
        }
    }

    PfifoPusherState state{};
    auto step = cxbx::nv2a::StepPfifoPusher(state, 0x00080100u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Header,
                   "increasing header") ||
       !ExpectEqual(state.get, 4, "header GET") ||
       !ExpectEqual(state.methodState, 0x00080100u,
                    "increasing header state") ||
       !ExpectEqual(state.dataCount, 0, "header DCOUNT"))
    {
        return 1;
    }

    step = cxbx::nv2a::StepPfifoPusher(state, 0x11111111u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Method,
                   "first increasing data") ||
       !ExpectEqual(step.subchannel, 0, "first method subchannel") ||
       !ExpectEqual(step.method, 0x100u, "first increasing method") ||
       !ExpectEqual(step.data, 0x11111111u, "first method data") ||
       !ExpectEqual(state.methodState, 0x00040104u,
                    "first increasing state") ||
       !ExpectEqual(state.dataCount, 1, "first method DCOUNT"))
    {
        return 1;
    }

    step = cxbx::nv2a::StepPfifoPusher(state, 0x22222222u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Method,
                   "second increasing data") ||
       !ExpectEqual(step.method, 0x104u, "second increasing method") ||
       !ExpectEqual(state.methodState, 0x00000108u,
                    "completed increasing state") ||
       !ExpectEqual(state.dataCount, 2, "completed method DCOUNT"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0x40086080u);
    step = cxbx::nv2a::StepPfifoPusher(state, 0x33333333u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Method,
                   "non-increasing data") ||
       !ExpectEqual(step.subchannel, 3, "non-increasing subchannel") ||
       !ExpectEqual(step.method, 0x80u, "non-increasing method") ||
       !ExpectEqual(state.methodState, 0x00046081u,
                    "non-increasing method state"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0x20000020u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Jump, "old jump") ||
       !ExpectEqual(state.get, 0x20u, "old jump target"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0x00000021u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Jump, "jump") ||
       !ExpectEqual(state.get, 0x20u, "jump target"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0x00000022u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Call, "call") ||
       !ExpectEqual(state.get, 0x20u, "call target") ||
       !ExpectEqual(state.subroutine, 5, "call return address"))
    {
        return 1;
    }

    step = cxbx::nv2a::StepPfifoPusher(state, 0x00000042u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Error, "nested call") ||
       step.error != PfifoPusherError::Call ||
       !ExpectEqual(state.get, 0x24u, "failed call GET") ||
       !ExpectEqual(state.subroutine, 5, "failed call subroutine"))
    {
        return 1;
    }

    state.get = 0x20u;
    step = cxbx::nv2a::StepPfifoPusher(state, 0x00020000u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Return, "return") ||
       !ExpectEqual(state.get, 4, "return target") ||
       !ExpectEqual(state.subroutine, 0, "cleared subroutine"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0x00020000u);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Error,
                   "return without call") ||
       step.error != PfifoPusherError::Return ||
       !ExpectEqual(state.get, 4, "failed return GET"))
    {
        return 1;
    }

    state = {};
    step = cxbx::nv2a::StepPfifoPusher(state, 0xDEADBEEFu);
    if(!ExpectKind(step.kind, PfifoPusherStepKind::Error,
                   "reserved command") ||
       step.error != PfifoPusherError::Reserved ||
       !ExpectEqual(state.get, 4, "reserved command GET"))
    {
        return 1;
    }

    if(!ExpectEqual(
           cxbx::nv2a::ApplyPfifoPusherError(
               0xF2345678u, PfifoPusherError::Protection),
           0xD2345678u, "protection error state") ||
       !ExpectEqual(
           cxbx::nv2a::ApplyPfifoPusherError(
               0xF2345678u, PfifoPusherError::Reserved),
           0x92345678u, "reserved error state"))
    {
        return 1;
    }

    PfifoInsertedCallbackState callbackState{};
    auto callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D8Cu, 0x00032850u);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D90u, 0x01000001u);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x0110u, 0);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x0100u, 7);
    if(!callback.ready ||
       !ExpectEqual(callback.address, 0x00032850u,
                    "read callback address") ||
       !ExpectEqual(callback.context, 0x01000001u,
                    "read callback context"))
    {
        return 1;
    }

    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D8Cu, 0x00045670u);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D90u, 0x05000002u);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x0100u, 6);
    if(!callback.ready ||
       !ExpectEqual(callback.address, 0x00045670u,
                    "write callback address") ||
       !ExpectEqual(callback.context, 0x05000002u,
                    "write callback context"))
    {
        return 1;
    }

    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D8Cu, 0xFFFFFFFFu);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D90u, 0);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x1D94u, 3);
    callback = cxbx::nv2a::ApplyPfifoInsertedCallbackMethod(
        callbackState, 0x0100u, 7);
    if(callback.ready)
    {
        std::fputs("ordinary clear methods decoded as an inserted callback\n",
                   stderr);
        return 1;
    }

    return 0;
}
