// SPDX-License-Identifier: MIT
#include "system_memory.h"

#include <array>
#include <barrier>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fstream>
#include <string>
#include <string_view>
#endif

namespace
{
using namespace cxbx::kernel;
constexpr auto Size = page::Size;
constexpr auto Read = MemoryAccess::Read;
constexpr auto Write = MemoryAccess::Write;

#define CHECK(condition)                                                        \
    do                                                                          \
    {                                                                           \
        if(!(condition))                                                        \
        {                                                                       \
            std::fprintf(stderr, "line %d failed: %s\n", __LINE__, #condition); \
            std::exit(1);                                                       \
        }                                                                       \
    } while(false)

// Compare with the actual host mapping independently of the page table.
bool HasAccess(void* address, std::uint32_t expected)
{
#ifdef _WIN32
    MEMORY_BASIC_INFORMATION region{};
    CHECK(VirtualQuery(address, &region, sizeof(region)) == sizeof(region));
    return expected ? region.State == MEM_COMMIT && region.Protect == expected : region.State == MEM_RESERVE;
#else
    std::ifstream maps("/proc/self/maps");
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    std::string line;
    while(std::getline(maps, line))
    {
        unsigned long long start = 0, end = 0;
        char flags[5]{};
        if(std::sscanf(line.c_str(), "%llx-%llx %4s", &start, &end, flags) != 3 || value < start || value >= end)
            continue;
        const char* access = expected == page::ReadWrite ? "rw-" : expected == page::ReadOnly ? "r--"
                                                                                              : "---";
        return std::string_view(flags, 3) == access;
    }
    return false;
#endif
}

void TestPages()
{
    PageReservation pages;
    CHECK(!pages.Reserve(0));
    CHECK(!pages.Reserve(Size + 1));
    CHECK(!pages.Reserve(Size, reinterpret_cast<void*>(UINTPTR_MAX - Size + 1)));
    CHECK(!pages.Reserve(Size, nullptr, ReservationSource::Launcher));
    CHECK(pages.Reserve(4 * Size));
    CHECK(!pages.Commit(0, Size, page::NoCache | page::WriteCombine | page::ReadOnly));
    auto* base = pages.Base();
    CHECK(base && pages.Size() == 4 * Size && !pages.Reserve(Size));
    CHECK(HasAccess(base, 0) && !pages.Translate(0, 1, Read));
    CHECK(!pages.Commit(1, Size, page::ReadWrite));
    CHECK(!pages.Commit(0, Size - 1, page::ReadWrite));
    CHECK(!pages.Commit(0, Size, page::ReadOnly | page::ReadWrite));
    CHECK(!pages.Commit(3 * Size, 2 * Size, page::ReadWrite));
    CHECK(pages.Commit(Size, 2 * Size, page::ReadWrite));
    CHECK(!pages.Commit(0, 2 * Size, page::ReadWrite));
    CHECK(HasAccess(base, 0) && HasAccess(base + Size, page::ReadWrite));
    CHECK(pages.Translate(Size, 2 * Size, Write) == base + Size);
    base[Size] = std::byte{ 19 };
    base[2 * Size] = std::byte{ 23 };
    PageReservation second;
    CHECK(!second.Reserve(4 * Size, base));
    CHECK(!second.Reserve(4 * Size, base, ReservationSource::Launcher));
    CHECK(!second.Base() && base[Size] == std::byte{ 19 });

    std::uint32_t old = 42;
    CHECK(!pages.Protect(Size - 1, 2, page::ReadOnly, old));
    CHECK(!pages.Protect(Size, SIZE_MAX, page::ReadOnly, old));
    CHECK(!pages.Protect(Size, 0, page::ReadOnly, old));
    CHECK(old == 42 && HasAccess(base + Size, page::ReadWrite));
    CHECK(pages.Protect(2 * Size + 1, 1, page::ReadOnly, old) && old == page::ReadWrite);
    CHECK(HasAccess(base + 2 * Size, page::ReadOnly));
    CHECK(pages.Translate(2 * Size - 1, 2, Read) && !pages.Translate(2 * Size - 1, 2, Write));
    CHECK(!pages.Translate(Size, SIZE_MAX, Read) && !pages.Translate(Size, 0, Write));
    CHECK(pages.Protect(2 * Size - 1, 2, page::NoAccess, old) && old == page::ReadWrite);
    CHECK(HasAccess(base + Size, page::NoAccess) && !pages.Translate(2 * Size, 1, Read));
    CHECK(pages.Protect(Size, 2 * Size, page::ReadWrite, old) && old == page::NoAccess);
    CHECK(!pages.Decommit(Size, Size - 1) && !pages.Decommit(4 * Size, Size));
    CHECK(pages.Decommit(Size, Size));
    CHECK(HasAccess(base + Size, 0) && !pages.Translate(Size, 1, Read));
    CHECK(pages.Commit(Size, Size, page::ReadWrite));
    CHECK(base[Size] == std::byte{} && base[2 * Size] == std::byte{ 23 });
    CHECK(pages.Release() && pages.Release() && !pages.Base() && !pages.Size());
    {
        PageReservation replacement;
        CHECK(replacement.Reserve(4 * Size, base));
    }
    CHECK(second.Reserve(4 * Size, base));
}

void TestHandoff()
{
    PageReservation owner;
#ifdef _WIN32
    auto* raw = static_cast<std::byte*>(VirtualAlloc(nullptr, 2 * Size, MEM_RESERVE, PAGE_NOACCESS));
    CHECK(raw && !owner.Reserve(2 * Size, raw));
    CHECK(!owner.Reserve(Size, raw, ReservationSource::Launcher));
    CHECK(VirtualAlloc(raw + Size, Size, MEM_COMMIT, PAGE_READWRITE));
    CHECK(!owner.Reserve(Size, raw, ReservationSource::Launcher));
    CHECK(!owner.Reserve(2 * Size, raw, ReservationSource::Launcher));
    CHECK(VirtualFree(raw + Size, Size, MEM_DECOMMIT));
    CHECK(owner.Reserve(2 * Size, raw, ReservationSource::Launcher));
    CHECK(owner.Commit(Size, Size, page::ReadWrite) && HasAccess(raw + Size, page::ReadWrite));
    CHECK(owner.Release() && owner.Reserve(2 * Size, raw));
#else
    PageReservation other;
    CHECK(other.Reserve(Size));
    CHECK(!owner.Reserve(Size, other.Base(), ReservationSource::Launcher));
    CHECK(!other.Commit(0, Size, page::ReadWrite | page::NoCache));
    CHECK(other.Protection(0) == 0 && HasAccess(other.Base(), 0));
#endif
}

void TestArena()
{
    SystemMemory arena;
    const auto base = SystemMemory::Base;
    CHECK(!arena.Owns(base) && !arena.Allocate(Size, page::ReadWrite));
    CHECK(arena.Reserve() && !arena.Reserve());
    CHECK(arena.Owns(base) && !arena.Owns(base - 1) && !arena.Owns(base + SystemMemory::Capacity));
    CHECK(!arena.Allocate(0, page::ReadWrite) && !arena.Allocate(UINT32_MAX, page::ReadWrite));
    CHECK(arena.Allocate(Size + 1, page::ReadWrite) == base);
    const auto next = arena.Allocate(1, page::ReadWrite);
    CHECK(next == base + 2 * Size);
    CHECK(arena.Remaining(base + 1) == 2 * Size - 1 && arena.Remaining(next) == Size);
    CHECK(arena.FromPhysical(1, 2 * Size - 1) == base + 1 && !arena.FromPhysical(1, 2 * Size));
    CHECK(!arena.Free(base + Size, 0) && !arena.Free(base, Size) && !arena.Free(base, 3 * Size));
    const auto stats = arena.Stats();
    CHECK(stats.count == 2 && stats.reserved == 3 * Size && stats.committed == stats.reserved);
    std::uint32_t old = 0;
    CHECK(arena.Protect(base, Size, page::ReadOnly, old) && old == page::ReadWrite);
    CHECK(arena.Protection(base) == page::ReadOnly && !arena.Translate(base, 1, Write));
    CHECK(arena.Free(base, Size + 1) == 2 && !arena.Free(base, 0));
    CHECK(!arena.Translate(base, 1, Read) && !arena.Remaining(base) && !arena.FromPhysical(1, 1));
    CHECK(arena.Translate(next, Size, Write) && arena.Free(next, 0) == 1);
    CHECK(arena.Stats().committed == 0 && arena.Stats().reserved == 3 * Size);

    for(std::size_t i = 0; i < SystemMemory::MaxAllocations; ++i)
        CHECK(arena.Allocate(Size, page::ReadWrite) == base + (i + 3) * Size);
    CHECK(!arena.Allocate(Size, page::ReadWrite));
    CHECK(arena.Free(base + 3 * Size, 0) == 1);
    CHECK(arena.Allocate(Size, page::ReadWrite) == base + (SystemMemory::MaxAllocations + 3) * Size);
}

void TestConcurrentAllocations()
{
    SystemMemory arena;
    CHECK(arena.Reserve());
    std::barrier allocated(4);
    const auto allocate = [&arena, &allocated]
    {
        for(int i = 0; i < 32; ++i)
        {
            const auto address = arena.Allocate(Size, page::ReadWrite);
            auto* ptr = arena.Translate(address, Size, Write);
            CHECK(ptr);
            *ptr = std::byte{ 5 };
            // Keep four allocations live together before racing frees and reuse.
            allocated.arrive_and_wait();
            CHECK(*ptr == std::byte{ 5 } && arena.Free(address, 0) == 1);
        }
    };
    {
        std::array<std::jthread, 4> workers;
        for(auto& worker : workers)
            worker = std::jthread(allocate);
    }
    const auto stats = arena.Stats();
    CHECK(!stats.committed && !stats.count && stats.reserved == 128 * Size);
}

void TestStacks()
{
    KernelStacks stacks;
    CHECK(!stacks.Create(0) && !stacks.Create(UINT32_MAX));
    auto* top = stacks.Create(Size + 1);
    CHECK(top && stacks.CommittedBytes() == 3 * Size);
    constexpr auto hostStackBytes = 64 * 1024;
    CHECK(HasAccess(top - 3 * Size - hostStackBytes, page::NoAccess));
    CHECK(HasAccess(top - 3 * Size, page::ReadWrite) && HasAccess(top - 2 * Size, page::ReadWrite));
    top[-1] = std::byte{ 8 };
    CHECK(!stacks.Remove(nullptr, top) && top[-1] == std::byte{ 8 });
    CHECK(stacks.Remove(top, nullptr) && !stacks.Remove(top, nullptr));
    top = stacks.Create(Size);
    CHECK(top && stacks.Remove(nullptr, top - Size) && !stacks.CommittedBytes());
}
} // namespace

int main()
try
{
    TestPages();
    TestHandoff();
    TestArena();
    TestConcurrentAllocations();
    TestStacks();
    return 0;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
