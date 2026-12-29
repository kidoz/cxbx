// SPDX-License-Identifier: MIT
#include "guest_rtl.h"
#include "guest_time.h"
#include "guest_completion.h"
#include "guest_virtual_range.h"
#include "movie_decommit.h"
#include "core/heap_ownership.h"

#include <array>
#include <atomic>
#include <thread>

#if defined(_WIN32) && !defined(_WIN64)
#include "win32/native_memory.h"
#include "win32/native_status.h"
#include <windows.h>
#endif

using namespace cxbx::kernel;

namespace
{
constexpr bool TestMovieDecommit()
{
    MovieDecommit pending;
    constexpr GuestVirtualRange packets{ 0x10000, 0x4000 };
    constexpr GuestVirtualRange locked{ 0x10310, 0x1800 };
    constexpr GuestVirtualRange workspace{ 0x20000, 0x8000 };
    if(pending.Hold(packets, 1, {}) || pending.Hold(packets, 1, { 0x13fff, 2 }) ||
       pending.Hold({ 0x10001, 0x3000 }, 1, locked) ||
       !pending.Hold(packets, 1, locked) || pending.Hold(workspace, 2, locked) ||
       pending.Hold(workspace, 1, {}) || pending.Hold({ 0x12000, 0x3000 }, 1, locked) ||
       !pending.Hold(workspace, 1, locked) || pending.Hold({ 0x30000, 0x1000 }, 1, locked))
    {
        return false;
    }
    std::array<GuestVirtualRange, 2> released{};
    unsigned count = 0;
    const auto release = [&](GuestVirtualRange r)
    { released[count++] = r; };
    pending.Drain(release);
    pending.Drain(release);
    return count == 2 && released[0].base == packets.base && released[0].size == packets.size &&
           released[1].base == workspace.base && released[1].size == workspace.size &&
           pending.Hold(packets, 2, locked);
}
static_assert(TestMovieDecommit());

constexpr bool TestTime()
{
    if(GuestTimeTicks({ 1601, 1, 1, 0, 0, 0, 0, 0 }) != 0 ||
       GuestTimeTicks({ 1900, 2, 29, 0, 0, 0, 0, 0 }) ||
       GuestTimeTicks({ 2000, 1, 1, 0, 0, 0, 1000, 0 }) ||
       GuestTimeTicks({ 5684, 1, 24, 2, 8, 0, 0, 0 }) != 0x11e1a30000000000ULL ||
       GuestTimeTicks({ 31000, 1, 1, 0, 0, 0, 0, 0 }) <= INT64_MAX)
    {
        return false;
    }
    const auto leap = GuestTimeTicks({ 2000, 2, 29, 23, 59, 59, 999, 0 });
    if(!leap)
    {
        return false;
    }
    const auto result = DecodeGuestMilliseconds(static_cast<std::int64_t>(*leap / TicksPerMillisecond));
    return result.year == 2000 && result.month == 2 && result.day == 29 && result.weekday == 2 &&
           result.hour == 23 && result.minute == 59 && result.second == 59 && result.milliseconds == 999 &&
           DecodeGuestMilliseconds(-1).year == 1600 && DecodeGuestMilliseconds(0).weekday == 1;
}
static_assert(TestTime());

bool TestOwnership()
{
    cxbx::HeapOwnership ownership;
    std::array<int, 4> heaps{};
    std::atomic<bool> passed{ true };
    const auto run = [&](int* owner)
    {
        std::array<int, 256> blocks{};
        for(int i = 0; i < 16; ++i)
        {
            for(auto& block : blocks)
            {
                ownership.Track(owner, &block);
            }
            for(auto& block : blocks)
            {
                if(ownership.Take(nullptr, &block) || !ownership.Take(owner, &block) || ownership.Take(owner, &block))
                {
                    passed = false;
                }
            }
        }
    };
    {
        std::array<std::jthread, 4> workers;
        for(std::size_t i = 0; i < workers.size(); ++i)
        {
            workers[i] = std::jthread(run, &heaps[i]);
        }
    }
    return passed && ownership.Take(nullptr, nullptr);
}

bool TestCompletion()
{
    int order = 0;
    const auto publish = [&]
    { order = 1; };
    const auto signal = [&](std::uint32_t id)
    {
        if(order != 1 || id != 4)
        {
            return 0xc0000008u;
        }
        order = 2;
        return 0u;
    };
    const auto queue = [&]
    { order = order == 2 ? 3 : -1; };
    if(FinishFileIo(0, 5, true, publish, signal, queue) || order != 3)
    {
        return false;
    }
    return FinishFileIo(0, 8, true, publish, signal, queue) == 0xc0000008u && order == 1;
}

bool TestStrings()
{
    static_assert(InitRtlString(1, 0xffff, true).capacity == 65534);
    static_assert(InitRtlString(0, 0, false).capacity == 0);
    static_assert(PlanRtlConversion(true, 32767, 0, true).status == 0xc00000f0u);
    static_assert(PlanRtlConversion(true, 65534, 0, false).status == 0xc00000f0u);
    static_assert(RtlBufferBytes(true, UINT32_MAX, UINT32_MAX) == UINT32_MAX - 1);
    static_assert(RtlBufferBytes(false, 7, 4) == 3);
    static_assert(PlanRtlConversion(true, 32766, 0, true).capacity == 65534);
    static_assert(!PlanRtlConversion(true, 2, 5, false).write);
    static_assert(PlanRtlConversion(false, 8, 3, false).length == 2);
    static_assert(PlanRtlConversion(false, 8, 3, false).status == 0x80000005u);
    static_assert(!PlanRtlConversion(false, 0, 0, false).write);
    static_assert(PlanRtlConversion(false, 12, 0, false).length == 0);
    constexpr char bytes[]{ 'A', 0, static_cast<char>(0xff) };
    std::uint16_t units[5]{};
    ConvertRtlString(units, bytes, 6);
    if(units[0] != 'A' || units[1] || units[2] != 255 || units[3])
    {
        return false;
    }
    units[3] = 256;
    char narrow[5]{};
    ConvertRtlString(narrow, units, 4);
    return narrow[0] == 'A' && !narrow[1] && narrow[2] == bytes[2] && narrow[3] == '?' && !narrow[4];
}

#if defined(_WIN32) && !defined(_WIN64)
bool TestNative()
{
    using namespace cxbx::platform;
    for(const auto status : { 0x102u, 0x103u, 0x80000005u, 0x8000001au, 0xc0000008u, 0xc0000034u, 0xc0000120u })
    {
        if(NativeDosError(status) != GuestDosError(status))
        {
            return false;
        }
    }
    NativeHeap heap{ NativeHeap::Create(HEAP_GROWABLE, nullptr, 0, 0, false) };
    if(!heap.handle)
    {
        return false;
    }
    auto* data = static_cast<unsigned char*>(heap.Allocate(HEAP_ZERO_MEMORY, 17));
    bool ok = data && heap.Owns(data) && heap.Size(0, data) >= 17 && !data[16];
    if(ok)
    {
        data[16] = 42;
        auto* next = static_cast<unsigned char*>(heap.Resize(HEAP_ZERO_MEMORY, data, 4096));
        ok = next && next[16] == 42 && !next[4095] && heap.Size(0, next) >= 4096;
        if(next)
        {
            data = next;
        }
    }
    ok = heap.Free(0, data) && ok;
    if(!HeapDestroy(heap.handle) || !ok)
    {
        return false;
    }

    void* base{};
    ULONG bytes = 4097;
    if(AllocateVirtual(&base, 0, &bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE))
    {
        return false;
    }
    MEMORY_BASIC_INFORMATION region{};
    ok = bytes == 8192 && QueryVirtual(base, region) && region.RegionSize == bytes && region.State == MEM_COMMIT;
    bytes = 0;
    return FreeVirtual(&base, &bytes, MEM_RELEASE) == 0 && ok;
}
#endif
} // namespace

int main()
{
    static_assert(CriticalState(0, 12).count == -1 && CriticalState(0, 12).owner == 0);
    static_assert(CriticalState(2, 12).count == 1 && CriticalState(2, 12).owner == 12);
    static_assert(CoverGuestPages(0x1fff, 2).base == 0x1000 && CoverGuestPages(0x1fff, 2).size == 8192);
    static_assert(CoverGuestPages(UINT32_MAX, 1).size == 4096 && !CoverGuestPages(UINT32_MAX, 2).size);
    static_assert(!CoverGuestPages(0, UINT32_MAX).size && !CoverGuestPages(42, 0).size);
    static_assert(CompleteIo(0x80000005, 16, GuestDosError).bytes == 16);
    static_assert(CompleteIo(0x80000005, 16, GuestDosError).error == 0);
    static_assert(CompleteIo(0xc0000008, 16, GuestDosError).error == 6);
    static_assert(CompleteIo(0xc0000008, 16, GuestDosError).bytes == 0);
#if defined(_WIN32) && !defined(_WIN64)
    if(!TestNative())
    {
        return 2;
    }
#endif
    return TestStrings() && TestCompletion() && TestOwnership() ? 0 : 1;
}
