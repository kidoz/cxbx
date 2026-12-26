#define POINTER_64 __ptr64
#include "guest_memory_range.h"
#include "mapped_range.h"

namespace
{
cxbx::kernel::MappedRegion QueryWin32Region(std::uintptr_t address)
{
    MEMORY_BASIC_INFORMATION region{};
    if(VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) != sizeof(region) ||
       region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0)
    {
        return {};
    }
    const DWORD protection = region.Protect & 0xFF;
    const bool writable = protection == PAGE_READWRITE || protection == PAGE_WRITECOPY ||
                          protection == PAGE_EXECUTE_READWRITE || protection == PAGE_EXECUTE_WRITECOPY;
    return { reinterpret_cast<std::uintptr_t>(region.BaseAddress), region.RegionSize, writable };
}
} // namespace

bool EmuIsWritableMemoryRange(PVOID address, SIZE_T size)
{
    return cxbx::kernel::IsMappedRange(reinterpret_cast<std::uintptr_t>(address), size,
                                       cxbx::kernel::MemoryAccess::Write, QueryWin32Region);
}

bool EmuIsReadableMemoryRange(const void* address, SIZE_T size)
{
    return cxbx::kernel::IsMappedRange(reinterpret_cast<std::uintptr_t>(address), size,
                                       cxbx::kernel::MemoryAccess::Read, QueryWin32Region);
}
