#define POINTER_64 __ptr64
#include "nv2a_push_reader.h"
#include "physical_map.h"
#include "hw/nv2a_pfifo.h"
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

bool PushReader::Read(bool host, ULONG dmaBase, ULONG get, ULONG limit,
                      ULONG address, ULONG& word, ULONG& remaining)
{
    remaining = 0;
    if(host)
    {
        if(!Contains(address))
        {
            MEMORY_BASIC_INFORMATION info{};
            size = 0;
            if(VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) == sizeof(info) &&
               info.State == MEM_COMMIT && (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0)
            {
                base = reinterpret_cast<ULONG>(info.BaseAddress);
                size = info.RegionSize;
            }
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
