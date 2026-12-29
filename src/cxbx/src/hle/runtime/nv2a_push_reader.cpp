#define POINTER_64 __ptr64
#include "nv2a_push_reader.h"
#include "physical_map.h"
#include "hw/nv2a_pfifo.h"
#include "host_pages.h"
#include <cstring>

namespace cxbx::nv2a
{
static bool EmuNv2aReadDmaWord(ULONG BaseAddress, ULONG Offset, ULONG* Value)
{
    ULONG PhysicalAddress = BaseAddress + Offset;

    if(!EmuIsPhysicalMapAddress(PhysicalAddress))
    {
        PhysicalAddress = EmuPhysicalMapBase + (PhysicalAddress & (EmuPhysicalMapEnd - EmuPhysicalMapBase));
    }

    return EmuReadPhysicalMap(PhysicalAddress, 4, Value);
}

bool PushReader::Contains(ULONG address) const
{
    return size >= sizeof(ULONG) && address >= base && address - base <= size - sizeof(ULONG);
}

void PushReader::PrepareRing(ULONG get, ULONG put)
{
    // QueryRegion may walk the remainder of the entire shared RAM mapping.
    // Probe only the pages in this submission. Keep reading the live words
    // so jumps and callbacks see updated contents. Wraps, very large batches
    // and failed probes use the ordinary checked reader.
    size = 0;
    if(put <= get || put - get > 256u * 1024u)
        return;

    constexpr ULONG page = kernel::page::Size;
    for(ULONG address = get; address < put;)
    {
        std::byte probe{};
        if(!kernel::host::ReadBytes(reinterpret_cast<const void*>(address), &probe, 1))
            return;
        const ULONG step = page - address % page;
        if(step >= put - address)
            break;
        address += step;
    }
    base = get;
    size = put - get;
}

bool PushReader::Read(bool host, ULONG dmaBase, ULONG get, ULONG limit,
                      ULONG address, ULONG& word, ULONG& remaining)
{
    remaining = 0;
    if(host)
    {
        if(!Contains(address))
        {
            const auto region = kernel::host::QueryRegion(address);
            base = region.base;
            size = region.readable ? region.size : 0;
        }
        if(Contains(address))
        {
            std::memcpy(&word, reinterpret_cast<const void*>(address), sizeof(word));
            remaining = size - (address - base) - sizeof(word);
            return true;
        }
    }

    // Only the directly mapped path may consume a batch after this word.
    if(!IsPfifoDmaWordInRange(get, limit))
    {
        return false;
    }
    return host ? EmuTryReadHost(address, &word, sizeof(word)) : EmuNv2aReadDmaWord(dmaBase, address, &word);
}
} // namespace cxbx::nv2a
