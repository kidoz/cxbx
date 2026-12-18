// Policy for a vectored exception handler that prunes dead SEH records from
// the chain it inherited (EmuVectoredExceptionHandler).
//
// The FS content-swap can restore an FS:[0] captured when the stack was
// deeper. The functions behind those records have returned, and unwinding
// through them raises STATUS_BAD_STACK mid-unwind. In the chain a handler
// inherits, a record below the faulting context's ESP is one of those dead
// ones -- every live registration of that context sits above its stack top
// -- and the first record at or above it is live.
//
// The handler's own frame is never among them: its prologue registered it
// after the fault, as the chain head, and its link is what the epilogue
// restores into FS:[0]. The repair is therefore a rewiring of that link, not
// a replacement of the TIB head: overwriting TIB->ExceptionList skips the
// handler's own frame, leaves every __try further down the handler
// unguarded, and is undone when the handler returns.
#pragma once

#include <cstdint>

constexpr std::uint32_t EmuSehChainEnd = 0xFFFFFFFFu;
constexpr std::uint32_t EmuSehPruneLimit = 64u;

// Reads the Next link of a registration record. False when the record is
// unreadable.
using EmuSehReadNext = bool (*)(void* context, std::uint32_t record,
                                std::uint32_t* next);

struct EmuSehPrune
{
    // The inherited chain starts with dead records and ends somewhere
    // provably live; the handler's own frame must link to Link.
    bool Rewire;
    std::uint32_t Link;
    std::uint32_t Pruned;
};

inline EmuSehPrune EmuSehPruneStaleRecords(std::uint32_t inherited,
                                           std::uint32_t faultEsp,
                                           EmuSehReadNext readNext,
                                           void* context)
{
    std::uint32_t candidate = inherited;
    std::uint32_t pruned = 0;
    while(pruned < EmuSehPruneLimit && candidate != EmuSehChainEnd &&
          candidate < faultEsp)
    {
        std::uint32_t next = 0;
        if(!readNext(context, candidate, &next))
        {
            return { false, 0, 0 }; // chain unusable: leave it alone
        }
        candidate = next;
        pruned++;
    }

    if(pruned != 0 && (candidate == EmuSehChainEnd || candidate >= faultEsp))
    {
        return { true, candidate, pruned };
    }
    return { false, 0, 0 };
}
