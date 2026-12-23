#include "system_memory_reservation.h"
#include "core/system_memory_arena.h"

#include <windows.h>
#include <cstdio>

namespace
{
constexpr ULONG EmuSystemMemoryBase = cxbx::core::SystemMemoryBase;
constexpr ULONG EmuSystemMemoryLimit = cxbx::core::SystemMemoryLimit;

static bool EmuQueryMemoryRegion(void* /*Context*/, std::uint32_t Address,
                                 cxbx::core::MemoryRegion* Region)
{
    MEMORY_BASIC_INFORMATION mbi;
    if(VirtualQuery((LPCVOID)(uintptr_t)Address, &mbi, sizeof(mbi)) != sizeof(mbi))
    {
        return false;
    }
    *Region = { (ULONG)mbi.BaseAddress, (ULONG)mbi.RegionSize, mbi.State,
                mbi.Protect, mbi.Type };
    return true;
}

// One-shot report of what keeps the arena from being reserved: until this
// line existed the failure was silent and every MmAllocateSystemMemory of
// the run returned NULL.
static void EmuReportSystemMemoryArenaFailure(ULONG Address, DWORD Error)
{
    cxbx::core::MemoryRegion Region = {};
    const char* State = "unqueryable";
    const char* Type = "";
    if(EmuQueryMemoryRegion(nullptr, Address, &Region))
    {
        State = Region.State == MEM_COMMIT    ? "committed"
                : Region.State == MEM_RESERVE ? "reserved"
                                              : "free";
        Type = Region.Type == MEM_PRIVATE  ? "private"
               : Region.Type == MEM_MAPPED ? "mapped"
               : Region.Type == MEM_IMAGE  ? "image"
                                           : "";
    }

    printf("EmuKrnl (0x%lX): *ARENA FAILED* system memory 0x%.08lX-0x%.08lX "
           "is not reserved (error %lu): 0x%.08lX +0x%.08lX is %s %s "
           "protect=0x%.08lX. MmAllocateSystemMemory returns NULL for this run.\n",
           GetCurrentThreadId(), EmuSystemMemoryBase, EmuSystemMemoryLimit,
           (ULONG)Error, Region.Base != 0 ? Region.Base : Address,
           Region.Size, State, Type, Region.Protect);
    fflush(stdout);
}

bool ReserveArena()
{
    auto* address = reinterpret_cast<void*>(EmuSystemMemoryBase);
    if(VirtualAlloc(address, EmuSystemMemoryLimit - EmuSystemMemoryBase, MEM_RESERVE, PAGE_NOACCESS))
    {
        return true;
    }
    const DWORD error = GetLastError();
    const auto check = cxbx::core::CheckReservedRange(EmuSystemMemoryBase, EmuSystemMemoryLimit,
                                                      EmuQueryMemoryRegion, nullptr);
    if(check.Verdict == cxbx::core::ReservedRangeVerdict::Reserved)
    {
        return true;
    }
    EmuReportSystemMemoryArenaFailure(check.Region.Base, error);
    return false;
}
} // namespace

bool EmuEnsureSystemMemoryArena()
{
    static const bool reserved = ReserveArena();
    return reserved;
}
