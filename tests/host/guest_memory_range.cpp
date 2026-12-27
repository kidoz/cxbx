// SPDX-License-Identifier: MIT
#include "mapped_range.h"
#include "core/section_reference.h"
#include "image_section.h"
#include <algorithm>

#include "guest_memory_range.h"
#include "host_pages.h"
#include "stable_page_buffers.h"
#include <array>
#include <limits>
#ifdef _WIN32
#include <windows.h>
#include "win32/native_call.h"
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

bool TestSectionReferences()
{
    using cxbx::kernel::ChangeSectionReference;
    std::uint32_t count{};
    unsigned updates{};
    const auto apply = [&]
    {
        ++updates;
        return true;
    };
    if(ChangeSectionReference(count, false, apply) || updates ||
       ChangeSectionReference(count, true, []
                              { return false; }) ||
       count ||
       !ChangeSectionReference(count, true, apply) || updates != 1 || count != 1 ||
       !ChangeSectionReference(count, true, apply) || updates != 1 || count != 2 ||
       !ChangeSectionReference(count, false, apply) || updates != 1 || count != 1 ||
       ChangeSectionReference(count, false, []
                              { return false; }) ||
       count != 1 ||
       !ChangeSectionReference(count, false, apply) || updates != 2 || count != 0)
    {
        return false;
    }
    count = UINT32_MAX;
    return !ChangeSectionReference(count, true, apply) && count == UINT32_MAX && updates == 2;
}

bool TestImageScan()
{
    using namespace cxbx::kernel;
    constexpr auto size = page::Size;
    PageReservation pages;
    std::uint32_t previous{};
    if(!pages.Allocate(4 * size, page::ReadWrite) ||
       !pages.Protect(size, size, page::ReadOnly, previous) ||
       !pages.Protect(2 * size, size, page::NoAccess, previous))
    {
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(pages.Base());
    const auto end = base + 3 * size + 8;
    // Cross the read-write/read-only boundary. Exclude every window touching
    // the hole and include both the first and last legal starts after it.
    ReadableImageScan scan(base + size - 3, end, 7);
    for(auto address = base + size - 3; address <= base + 2 * size - 7; ++address)
    {
        if(scan.Next() != address)
        {
            return false;
        }
    }
    ReadableImageScan shortRun(base + 2 * size - 2, end, 8);
    return scan.Next() == end - 8 && scan.Next() == end - 7 && !scan.Next() && !scan.Next() &&
           shortRun.Next() == end - 8 && !shortRun.Next() &&
           !ReadableImageScan(base, end, 0).Next() && !ReadableImageScan(end, base, 1).Next() &&
           !ReadableImageScan(base, end, end - base + 1).Next();
}

bool TestImageSections()
{
    using namespace cxbx::kernel;
    constexpr auto size = page::Size;
    PageReservation pages;
    if(pages.Allocate(0, page::ReadWrite) || pages.Allocate(UINT32_MAX, page::ReadWrite) ||
       !pages.Allocate(3 * size - 1, page::ReadWrite) || pages.Size() != 3 * size ||
       pages.Allocate(size, page::ReadWrite))
    {
        return false;
    }
    auto* data = reinterpret_cast<std::uint8_t*>(pages.Base());
    std::fill_n(data, pages.Size(), 0x55);
    const NativeImage image{ reinterpret_cast<std::uintptr_t>(data), 2 * size };
    std::span<std::uint8_t> section(data + size - 2, 6);
    constexpr std::array<std::uint8_t, 4> saved{ 1, 2, 3, 4 };
    std::uint32_t previous{};
    if(!pages.Protect(0, size, page::ExecuteRead, previous) || previous != page::ReadWrite ||
       !pages.Protect(size, size, page::NoAccess, previous) ||
       image.Restore(section, saved) || data[size - 1] != 0x55 ||
       !pages.Protect(size, size, page::ReadOnly, previous) ||
       image.Contains(data + 2 * size - 1, 2) || image.Contains(data, 0) ||
       image.Restore(section.first(3), saved) || !image.Restore(section, saved))
    {
        return false;
    }
    const auto first = host::QueryRegion(image.base);
    const auto second = host::QueryRegion(image.base + size);
    if(!first.executable || first.writable || second.executable || second.writable ||
       !std::equal(saved.begin(), saved.end(), section.begin()) || section[4] || section[5] ||
       !image.Restore(section, {}))
    {
        return false;
    }
    return data[size - 3] == 0x55 && data[size + 4] == 0x55 &&
           std::all_of(section.begin(), section.end(), [](auto byte)
                       { return byte == 0; }) &&
           !EmuIsWritableMemoryRange(data + size - 1, 1) && !EmuIsWritableMemoryRange(data + size, 1);
}

bool TestStandalonePages()
{
    using namespace cxbx::kernel;
    constexpr auto size = 4 * page::Size;
    if(host::AllocatePages(0, page::ReadWrite) || host::AllocatePages(size - 1, page::ReadWrite) ||
       host::AllocatePages(size, page::ReadOnly | page::ReadWrite))
    {
        return false;
    }
    auto* data = host::AllocatePages(size, page::ReadWrite);
    if(!data || reinterpret_cast<std::uintptr_t>(data) % page::Size ||
       !EmuIsWritableMemoryRange(data, size) || data[size - 1] != std::byte{} ||
       !host::DecommitPages(data, page::Size) || EmuIsReadableMemoryRange(data, 1) ||
       !host::ReleasePages(data, size))
    {
        return false;
    }
    data = host::AllocatePages(size, page::ReadOnly);
    return data && EmuIsReadableMemoryRange(data, size) && !EmuIsWritableMemoryRange(data, 1) &&
           host::ReleasePages(data, size);
}

bool TestNativeRanges()
{
    using namespace cxbx::kernel;
    constexpr auto size = page::Size;
    PageReservation pages;
    if(!pages.Reserve(3 * size) || !pages.Commit(0, 2 * size, page::ReadWrite))
    {
        return false;
    }
    auto* data = pages.Base();
    std::array<unsigned char, 4> copy{};
    std::uint32_t previous{};
    data[size - 1] = std::byte{ 42 };
    data[size] = std::byte{ 17 };
    if(!pages.Protect(size, size, page::ReadOnly, previous) ||
       !EmuIsReadableMemoryRange(data, 2 * size) || EmuIsWritableMemoryRange(data + size - 1, 2) ||
       !EmuIsWritableMemoryRange(data, size) || EmuReadableRegionSize(data + size - 1) != 1 ||
       !EmuReadMemory(data + size - 1, copy.data(), 2) || copy[0] != 42 || copy[1] != 17)
    {
        return false;
    }
    if(EmuReadablePrefix(data + 1, 3 * size - 1) != 2 * size - 1 ||
       EmuIsReadableMemoryRange(data + size, size + 1) ||
       EmuReadMemory(data + 2 * size - 1, copy.data(), 2) ||
       EmuReadMemory(data, copy.data(), 0) || EmuReadMemory(nullptr, copy.data(), 1) ||
       EmuReadMemory(data, nullptr, 1) || EmuReadableRegionSize(data + 2 * size))
    {
        return false;
    }
    // A row pitch may span unreadable padding beyond the last active byte.
    copy.fill(0xcc);
    if(!EmuReadMemoryRows(data + size - 1, size, copy.data(), 2, 2, 1) ||
       copy != std::array<unsigned char, 4>{ 42, 0xcc, 0, 0xcc } ||
       !EmuReadMemoryRows(data + size - 1, 1, copy.data(), 1, 2, 1) || copy[1] != 17 ||
       EmuReadMemoryRows(data + size, size, copy.data(), 1, 2, 1) ||
       EmuReadMemoryRows(data, 1, copy.data(), 2, 2, 2) ||
       EmuReadMemoryRows(data, 2, copy.data(), 1, 2, 2) ||
       EmuReadMemoryRows(data, SIZE_MAX, copy.data(), 2, 2, 1) ||
       EmuReadMemoryRows(data, 0, copy.data(), 0, 1, 0))
    {
        return false;
    }
    return pages.Decommit(size, size) && EmuReadablePrefix(data + size - 1, 2) == 1 &&
           !EmuIsReadableMemoryRange(data, 2 * size);
}

bool TestGuestBacking()
{
    using namespace cxbx::kernel;
    constexpr auto size = page::Size;
    PageReservation pages;
    if(host::BackGuestPages(nullptr, size) || !pages.Reserve(2 * size))
    {
        return false;
    }
    auto* base = pages.Base();
    if(host::BackGuestPages(base, 0) || host::BackGuestPages(base, SIZE_MAX))
    {
        return false;
    }
#ifdef _WIN32
    // Native titles can point into an existing launcher reservation.
    return host::BackGuestPages(base + 3, size) && EmuIsWritableMemoryRange(base, 2 * size);
#else
    // A request at an occupied address must not replace the live mapping.
    if(host::BackGuestPages(base + 3, size) || EmuIsReadableMemoryRange(base, size) ||
       !pages.Release() || !host::BackGuestPages(base + 3, size))
    {
        return false;
    }
    const bool valid = EmuIsWritableMemoryRange(base, 2 * size);
    return host::ReleasePages(base, 2 * size) && valid;
#endif
}

bool TestStablePageBuffers()
{
    constexpr auto minimum = 64 * 1024;
    cxbx::kernel::StablePageBuffers scratch;
    std::array<int, 40> owners{};
    auto* first = scratch.Acquire(&owners[0], 16);
    if(!first || !EmuIsWritableMemoryRange(first, minimum) ||
       EmuIsReadableMemoryRange(first + minimum, 1) ||
       scratch.Acquire(&owners[0], minimum) != first || scratch.Acquire(nullptr, 1) == first)
    {
        return false;
    }
    first[0] = std::byte{ 7 };
    for(auto& owner : owners)
    {
        if(!scratch.Acquire(&owner, 16))
        {
            return false;
        }
    }
    auto* grown = scratch.Acquire(&owners[0], minimum + 1);
    return grown && grown != first && scratch.Acquire(&owners[0], minimum + 1) == grown &&
           EmuIsWritableMemoryRange(grown, minimum + 1) &&
           !EmuIsReadableMemoryRange(grown + minimum + cxbx::kernel::page::Size, 1) &&
           first[0] == std::byte{ 7 } && !scratch.Acquire(&owners[0], UINT32_MAX);
}

#ifdef _WIN32
bool TestNativeCall()
{
    using namespace cxbx::platform;
    constexpr DWORD testCode = 0xe0000042;
    const auto fault = []
    {
        RaiseException(testCode, 0, 0, nullptr);
        return 1;
    };
    unsigned long observed{};
    return !TryNativeCall(fault, &observed) && observed == testCode &&
           NativeCallOr(42, fault) == 42 && NativeCallOr(42, []
                                                         { return 7; }) == 7 &&
           TryNativeCall([] {});
}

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
    if(!TestImageScan())
    {
        return 10;
    }
    if(!TestSectionReferences() || !TestImageSections())
    {
        return 9;
    }
    if(!TestStandalonePages())
    {
        return 8;
    }
    if(!TestNativeRanges())
    {
        return 5;
    }
    if(!TestGuestBacking())
    {
        return 6;
    }
    if(!TestStablePageBuffers())
    {
        return 7;
    }
#ifdef _WIN32
    if(!TestNativeCall() || !TestWindowsPages())
    {
        return 4;
    }
#endif
    return 0;
}
