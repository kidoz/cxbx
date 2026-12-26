// Host coverage for the vectored exception handler's SEH chain repair: the
// walk that decides which records of the inherited chain are dead and where
// the handler's own frame must link instead.
#include "win32/cxbxkrnl/seh_chain_policy.h"

#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

namespace
{

// A scripted registration chain: each entry is a record and its Next link.
// Records below UnreadableBelow cannot be read.
struct Chain
{
    std::vector<std::pair<std::uint32_t, std::uint32_t>> Links;
    std::uint32_t UnreadableBelow = 0;
};

bool ReadNext(void* context, std::uint32_t record, std::uint32_t* next)
{
    const auto& chain = *static_cast<Chain*>(context);
    if(record < chain.UnreadableBelow)
    {
        return false;
    }
    for(const auto& link : chain.Links)
    {
        if(link.first == record)
        {
            *next = link.second;
            return true;
        }
    }
    return false;
}

constexpr std::uint32_t FaultEsp = 0x1835F000u;

bool Expect(const char* name, bool rewire, std::uint32_t link,
            std::uint32_t pruned, const EmuSehPrune& actual)
{
    if(actual.Rewire != rewire || actual.Link != link || actual.Pruned != pruned)
    {
        std::fprintf(stderr,
                     "SEH chain policy: %s failed (rewire %d, link 0x%08X, pruned %u)\n",
                     name, actual.Rewire ? 1 : 0, actual.Link, actual.Pruned);
        return false;
    }
    return true;
}

EmuSehPrune Walk(const Chain& chain, std::uint32_t inherited)
{
    return EmuSehPruneStaleRecords(inherited, FaultEsp, ReadNext,
                                   const_cast<Chain*>(&chain));
}

} // namespace

int main()
{
    // A healthy chain: nothing below the faulting ESP, nothing to do.
    {
        Chain chain{ { { 0x1835F100u, 0x1835F200u }, { 0x1835F200u, EmuSehChainEnd } } };
        if(!Expect("healthy chain", false, 0, 0, Walk(chain, 0x1835F100u)))
            return 1;
    }

    // The record at the faulting ESP is live (a __try whose record is its
    // stack top); only what lies below it is dead.
    {
        Chain chain{ { { FaultEsp, 0x1835F200u } } };
        if(!Expect("record at ESP", false, 0, 0, Walk(chain, FaultEsp)))
            return 1;
    }

    // Dead records, then a live one: link straight to the live one.
    {
        Chain chain{ { { 0x1835E000u, 0x1835E100u }, { 0x1835E100u, 0x1835F100u }, { 0x1835F100u, EmuSehChainEnd } } };
        if(!Expect("dead then live", true, 0x1835F100u, 2, Walk(chain, 0x1835E000u)))
            return 1;
    }

    // Dead records up to the end of the chain.
    {
        Chain chain{ { { 0x1835E000u, EmuSehChainEnd } } };
        if(!Expect("dead to the end", true, EmuSehChainEnd, 1, Walk(chain, 0x1835E000u)))
            return 1;
    }

    // An unreadable record inside the dead run: the chain is unusable and
    // must be left exactly as it is.
    {
        Chain chain{ { { 0x1835E000u, 0x1835E100u }, { 0x1835E100u, 0x1835F100u } }, 0x1835E080u };
        if(!Expect("unreadable record", false, 0, 0, Walk(chain, 0x1835E000u)))
            return 1;
    }
    {
        Chain chain{ { { 0x1835E000u, 0x1835F100u } }, 0x1835E100u };
        if(!Expect("unreadable head", false, 0, 0, Walk(chain, 0x1835E000u)))
            return 1;
    }

    // A dead run longer than the limit cannot be proven to end somewhere
    // live: no rewiring.
    {
        Chain chain;
        for(std::uint32_t i = 0; i <= EmuSehPruneLimit + 1; i++)
        {
            const std::uint32_t record = 0x18340000u + i * 0x10u;
            chain.Links.emplace_back(record, record + 0x10u);
        }
        if(!Expect("over the limit", false, 0, 0, Walk(chain, 0x18340000u)))
            return 1;
    }

    std::puts("SEH chain policy: stale-record walk verified");
    return 0;
}
