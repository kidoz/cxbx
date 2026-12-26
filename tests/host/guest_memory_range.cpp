// SPDX-License-Identifier: MIT
#include "mapped_range.h"

#ifdef _WIN32
#include "guest_memory_range.h"
#endif

using cxbx::kernel::IsMappedRange;
using cxbx::kernel::MappedRegion;
using cxbx::kernel::MemoryAccess;

namespace
{
MappedRegion Query(std::uintptr_t address)
{
    if(address >= 0x1000 && address < 0x2000)
    {
        return { 0x1000, 0x1000, true };
    }
    if(address >= 0x2000 && address < 0x3000)
    {
        return { 0x2000, 0x1000, false };
    }
    return {};
}

#ifdef _WIN32
bool TestWindowsPages()
{
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const std::size_t page = system.dwPageSize;
    auto* bytes = static_cast<std::byte*>(VirtualAlloc(nullptr, 2 * page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if(!bytes)
    {
        return false;
    }
    DWORD previous = 0;
    const bool valid = EmuIsWritableMemoryRange(bytes, 2 * page) &&
                       VirtualProtect(bytes + page, page, PAGE_READONLY, &previous) &&
                       EmuIsReadableMemoryRange(bytes, 2 * page) &&
                       EmuIsWritableMemoryRange(bytes, page) &&
                       !EmuIsWritableMemoryRange(bytes + page - 1, 2) &&
                       VirtualProtect(bytes + page, page, PAGE_READWRITE | PAGE_GUARD, &previous) &&
                       !EmuIsReadableMemoryRange(bytes + page - 1, 2) &&
                       VirtualFree(bytes + page, page, MEM_DECOMMIT) &&
                       !EmuIsReadableMemoryRange(bytes, 2 * page);
    return VirtualFree(bytes, 0, MEM_RELEASE) && valid;
}
#endif
} // namespace

int main()
{
    if(!IsMappedRange(0x1800, 0x800, MemoryAccess::Write, Query) ||
       !IsMappedRange(0x1800, 0x1800, MemoryAccess::Read, Query) ||
       IsMappedRange(0x1FFF, 2, MemoryAccess::Write, Query) ||
       IsMappedRange(0x1800, 0x1801, MemoryAccess::Read, Query))
    {
        return 1;
    }
    constexpr auto last = (std::numeric_limits<std::uintptr_t>::max)();
    int calls = 0;
    const auto countQuery = [&](std::uintptr_t address)
    {
        ++calls;
        return Query(address);
    };
    if(IsMappedRange(0, 1, MemoryAccess::Read, countQuery) ||
       IsMappedRange(0x1000, 0, MemoryAccess::Read, countQuery) ||
       IsMappedRange(last - 1, 2, MemoryAccess::Read, countQuery) || calls != 0)
    {
        return 2;
    }
    const auto gap = [](std::uintptr_t address)
    { return MappedRegion{ address + 1, 10, true }; };
    const auto stale = [](std::uintptr_t address)
    { return MappedRegion{ address - 1, 1, true }; };
    const auto wrapped = [](std::uintptr_t address)
    { return MappedRegion{ address, 8, true }; };
    if(IsMappedRange(0x1000, 1, MemoryAccess::Read, gap) ||
       IsMappedRange(0x1000, 1, MemoryAccess::Read, stale) ||
       IsMappedRange(last - 4, 1, MemoryAccess::Read, wrapped))
    {
        return 3;
    }
#ifdef _WIN32
    if(!TestWindowsPages())
    {
        return 4;
    }
#endif
    return 0;
}
