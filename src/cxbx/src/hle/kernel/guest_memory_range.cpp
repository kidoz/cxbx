#define POINTER_64 __ptr64
#include "guest_memory_range.h"

namespace
{
bool IsMappedRange(const void* address, SIZE_T size, bool writable)
{
    auto current = reinterpret_cast<ULONG_PTR>(address);
    const auto end = current + size;
    if(!address || end <= current)
    {
        return false;
    }
    while(current < end)
    {
        MEMORY_BASIC_INFORMATION region{};
        if(VirtualQuery(reinterpret_cast<const void*>(current), &region, sizeof(region)) != sizeof(region) ||
           region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
        {
            return false;
        }
        if(writable)
        {
            switch(region.Protect & 0xFF)
            {
                case PAGE_READWRITE:
                case PAGE_WRITECOPY:
                case PAGE_EXECUTE_READWRITE:
                case PAGE_EXECUTE_WRITECOPY:
                    break;
                default:
                    return false;
            }
        }
        const auto next = reinterpret_cast<ULONG_PTR>(region.BaseAddress) + region.RegionSize;
        if(next <= current)
        {
            return false;
        }
        current = next;
    }
    return true;
}
} // namespace

bool EmuIsWritableMemoryRange(PVOID address, SIZE_T size)
{
    return IsMappedRange(address, size, true);
}

bool EmuIsReadableMemoryRange(const void* address, SIZE_T size)
{
    return IsMappedRange(address, size, false);
}
