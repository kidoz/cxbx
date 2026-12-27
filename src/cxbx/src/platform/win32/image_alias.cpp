#include "image_alias.h"

#define POINTER_64 __ptr64
#include <windows.h>

namespace cxbx::kernel
{
// Reloading titles can release their original image and reserve a larger
// replacement at the same address. Windows still owns the converted PE,
// including its padded sections. Query the mapping because the title can
// already have overwritten the in-memory PE header.
bool IsImageAlias(std::uint32_t image, std::uint32_t base, std::uint32_t size)
{
    if(!ValidImageRequest(image, base, size))
        return false;
    MEMORY_BASIC_INFORMATION info{};
    return VirtualQuery(reinterpret_cast<void*>(base), &info, sizeof(info)) == sizeof(info) &&
           info.Type == MEM_IMAGE && info.AllocationBase == reinterpret_cast<void*>(image);
}

std::int32_t AliasImageAllocation(std::uint32_t image, std::uint32_t base, std::uint32_t size, std::uint32_t type, std::uint32_t protect)
{
    constexpr long conflict = static_cast<long>(0xC0000018u);
    MEMORY_BASIC_INFORMATION first{};
    if(!size || !ValidImageRequest(image, base, size) ||
       VirtualQuery(reinterpret_cast<void*>(base), &first, sizeof(first)) != sizeof(first) ||
       first.Type != MEM_IMAGE || first.AllocationBase != reinterpret_cast<void*>(image) || first.State != MEM_COMMIT)
        return conflict;

    const ULONG end = base + size;
    ULONG cursor = base;
    while(cursor < end)
    {
        MEMORY_BASIC_INFORMATION info{};
        if(VirtualQuery(reinterpret_cast<void*>(cursor), &info, sizeof(info)) != sizeof(info))
            return conflict;
        if(info.State == MEM_FREE)
            break;
        // Never change a stack, a mapped file or a different loaded module.
        if(info.Type != MEM_IMAGE || info.AllocationBase != first.AllocationBase || info.State != MEM_COMMIT)
            return conflict;
        const auto next = reinterpret_cast<ULONG>(info.BaseAddress) + info.RegionSize;
        if(next <= cursor)
            return conflict;
        cursor = next < end ? next : end;
    }

    // Reserve the entire extension before changing protection on the image.
    // VirtualAlloc rounds reservations down to the allocation granularity.
    void* extension = nullptr;
    if(cursor < end)
    {
        auto* start = reinterpret_cast<void*>(cursor);
        extension = VirtualAlloc(start, end - cursor, (type & ~MEM_TOP_DOWN) | MEM_RESERVE, protect);
        if(extension != start)
        {
            if(extension)
                VirtualFree(extension, 0, MEM_RELEASE);
            return conflict;
        }
    }

    DWORD previous{};
    if(!VirtualProtect(reinterpret_cast<void*>(base), cursor - base, PAGE_EXECUTE_READWRITE, &previous))
    {
        if(extension)
            VirtualFree(extension, 0, MEM_RELEASE);
        return conflict;
    }
    return 0;
}
} // namespace cxbx::kernel
