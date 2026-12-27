// SPDX-License-Identifier: GPL-2.0-or-later
// Extracted from kernel_emulation.cpp, copyright 2002-2003 Aaron Robinson.
#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}

#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "core/trace.h"
#include "core/environment.h"
#include "core/profile_clock.h"
#include "guest_memory_range.h"
#include "dispatcher_wait.h"
#include "display_interrupt.h"
#include "thread_suspend.h"
#include "io_completion.h"
#include "object_wait.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <intrin.h>

cxbx::kernel::GuestDispatcher<xboxkrnl::DISPATCHER_HEADER>& EmuDispatcher()
{
    static cxbx::kernel::GuestDispatcher<xboxkrnl::DISPATCHER_HEADER> dispatcher;
    return dispatcher;
}

void EmuInitializeListHead(xboxkrnl::LIST_ENTRY* List)
{
    if(List != NULL)
    {
        List->Flink = List;
        List->Blink = List;
    }
}

// LTCG can inline a later BlockUntilVerticalBlank into the title's .text.
// Remember only an event already paced for native D3D, until reinitialized.
static std::atomic<void*> g_EmuPacedDisplayEvent{};

void EmuInitializeDispatcherHeader(xboxkrnl::DISPATCHER_HEADER* Header, UCHAR Type, LONG SignalState)
{
    void* previous = Header;
    g_EmuPacedDisplayEvent.compare_exchange_strong(previous, nullptr);
    if(Header == NULL || !EmuIsWritableMemoryRange(Header, sizeof(*Header)))
    {
        return;
    }

    Header->Type = Type;
    Header->Absolute = 0;
    Header->Size = sizeof(*Header) / sizeof(ULONG);
    Header->Inserted = 0;
    Header->SignalState = SignalState;
    EmuInitializeListHead(&Header->WaitListHead);
}

static cxbx::kernel::Deadline DispatcherDeadline(const xboxkrnl::LARGE_INTEGER* timeout)
{
    return timeout ? cxbx::kernel::WaitDeadline(timeout->QuadPart) : (cxbx::kernel::Deadline::max)();
}

static void ServiceDispatcherApcs()
{
    // Xbox kernel completion APCs can run during non-alertable waits too.
    // Avoid nested delivery while an APC is already executing on this thread.
    if(EmuCanDeliverIoApc())
    {
        SleepEx(0, TRUE);
    }
}

// Explicit completion keeps every trace write on the host side of EmuSwapFS.
// A nested APC can start another wait before the first one returns.
struct DispatcherTrace
{
    bool enabled = cxbx::trace::IsEnabled(cxbx::trace::Channel::Sync);
    std::uint32_t id = 0;

    void Begin(cxbx::trace::WaitKind kind, DWORD count, ULONG caller,
               const xboxkrnl::LARGE_INTEGER* timeout, bool supported) noexcept
    {
        if(!enabled)
        {
            return;
        }
        using Mode = cxbx::trace::WaitMode;
        Mode mode = Mode::Infinite;
        if(timeout != nullptr)
        {
            mode = !supported ? Mode::Unknown : timeout->QuadPart == 0 ? Mode::Poll
                                                                       : Mode::Finite;
        }
        id = cxbx::trace::RecordDetail(cxbx::trace::Event::WaitBegin,
                                       static_cast<std::uint32_t>(kind),
                                       static_cast<std::uint32_t>(mode), count, caller);
    }

    void Object(DWORD index, const xboxkrnl::DISPATCHER_HEADER* header) const noexcept
    {
        cxbx::trace::RecordDetail(cxbx::trace::Event::WaitObject, id, index, header->Type,
                                  reinterpret_cast<std::uintptr_t>(header));
    }

    void End(cxbx::trace::WaitResult result, NTSTATUS status, DWORD winner = MAXDWORD) const noexcept
    {
        if(enabled)
        {
            cxbx::trace::RecordDetail(cxbx::trace::Event::WaitEnd, id,
                                      static_cast<std::uint32_t>(result),
                                      static_cast<std::uint32_t>(status), winner);
        }
    }
};

// Xbox ABI: 8 stdcall parameters, `ret 0x20`. This implementation previously
// omitted WaitReason (7 parameters, `ret 0x1C`), so every call leaked 4 bytes
// of the caller's stack and shifted WaitMode/Alertable/Timeout/WaitBlockArray
// into the wrong slots -- a polling title bled its stack dry at a rate set by
// its loop (NFS Underground's loader died of stack exhaustion after ~28k
// calls on a 124 KiB stack, wherever the committed floor happened to be).
extern "C" NTSTATUS NTAPI EmuKeWaitForMultipleObjects(
    IN ULONG Count,
    IN PVOID Object[],
    IN ULONG WaitType,
    IN ULONG WaitReason,
    IN UCHAR WaitMode,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout,
    IN PVOID WaitBlockArray)
{
    void* CallerRet = __builtin_return_address(0);
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();

    // Rate-limit the entry trace: a title that polls (NFS Underground pumps a
    // two-event WaitAny tens of thousands of times) otherwise floods the log.
    bool TraceThisCall = false;
    {
        static std::atomic<LONG> CallCount{};
        const LONG Call = ++CallCount;
        TraceThisCall = Call <= 20 || (static_cast<ULONG>(Call) & 0xFFFu) == 0;
        if(TraceThisCall)
        {
            printf("EmuKrnl (0x%X): KeWaitForMultipleObjects count=%lu waitType=0x%.08lX alertable=%lu (call %ld).\n",
                   cxbx::trace::HostThreadId(), Count, WaitType, (ULONG)Alertable, Call);
            for(ULONG Index = 0; Index < Count && Index < 8 && Object != NULL; Index++)
            {
                const xboxkrnl::DISPATCHER_HEADER* Header =
                    (const xboxkrnl::DISPATCHER_HEADER*)Object[Index];
                if(Header != NULL && EmuIsWritableMemoryRange((PVOID)Header, sizeof(*Header)))
                {
                    printf("EmuKrnl (0x%X):   object[%lu]=%p type=%u signal=%ld\n",
                           cxbx::trace::HostThreadId(), Index, Object[Index],
                           (unsigned)Header->Type, (LONG)EmuDispatcher().Read(*Header));
                }
                else
                {
                    printf("EmuKrnl (0x%X):   object[%lu]=%p (unreadable)\n",
                           cxbx::trace::HostThreadId(), Index, Object[Index]);
                }
            }
            if(EmuSyncTraceEnabled())
            {
                printf("SYNC| ke-wait tid=0x%X count=%lu waitType=0x%lX timeout=%s "
                       "caller=0x%08lX obj0=%p obj1=%p\n",
                       cxbx::trace::HostThreadId(), Count, WaitType,
                       Timeout != NULL ? "finite" : "infinite",
                       (ULONG)(uintptr_t)CallerRet,
                       (Count > 0 && Object != NULL) ? Object[0] : NULL,
                       (Count > 1 && Object != NULL) ? Object[1] : NULL);
            }
            fflush(stdout);
        }
    }

    xboxkrnl::DISPATCHER_HEADER* headers[64];
    bool AllSupported = Count > 0 && Count <= 64 && Object != NULL;
    for(ULONG Index = 0; AllSupported && Index < Count; Index++)
    {
        xboxkrnl::DISPATCHER_HEADER* Header =
            (xboxkrnl::DISPATCHER_HEADER*)Object[Index];
        headers[Index] = Header;
        if(Header == NULL || !EmuIsWritableMemoryRange(Header, sizeof(*Header)) ||
           !EmuDispatcher().Supports(*Header))
        {
            AllSupported = false;
        }
    }

    DispatcherTrace trace;
    trace.Begin(WaitType == 1 ? cxbx::trace::WaitKind::Any : cxbx::trace::WaitKind::All,
                Count, reinterpret_cast<std::uintptr_t>(CallerRet), Timeout, AllSupported);
    if(trace.enabled && AllSupported)
    {
        for(ULONG index = 0; index < Count; ++index)
        {
            trace.Object(index, static_cast<const xboxkrnl::DISPATCHER_HEADER*>(Object[index]));
        }
    }
    if(!AllSupported)
    {
        // Preserve the legacy permissive result for object types the HLE does
        // not model: blocking them would introduce a new indefinite hang
        // without implementing their wake mechanism.
        trace.End(cxbx::trace::WaitResult::Fallback, STATUS_SUCCESS);
        EmuWaitForGuestResume();
        EmuSwapFS(); // Xbox FS
        return STATUS_SUCCESS;
    }

    const auto mode = WaitType == 1 ? cxbx::kernel::WaitMode::Any : cxbx::kernel::WaitMode::All;
    const int result = EmuDispatcher().Wait({ headers, Count }, mode, DispatcherDeadline(Timeout), ServiceDispatcherApcs, {}, EmuDispatcherSuspension());
    const NTSTATUS status = result < 0 ? static_cast<NTSTATUS>(STATUS_TIMEOUT) : static_cast<NTSTATUS>(STATUS_WAIT_0) + result;
    if(result < 0)
    {
        trace.End(cxbx::trace::WaitResult::Timeout, status);
    }
    else
    {
        trace.End(cxbx::trace::WaitResult::Satisfied, status, WaitType == 1 ? result : MAXDWORD);
    }
    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS
    return status;
}

static void EmuTraceDispatcherWait(cxbx::trace::Event Event, DWORD Started)
{
    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Sync))
    {
        cxbx::trace::RecordBinary(Event, cxbx::Milliseconds32() - Started);
    }
}

static bool EmuIsNativeD3dWaitCaller(ULONG Caller)
{
    if(g_pXbeHeader == NULL || Caller < g_pXbeHeader->dwBaseAddr ||
       Caller >= g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        return false;
    }

    // The section table must come from the repaired header at the image base:
    // its dwSectionHeadersAddr points at the relocated shadow table whose
    // name pointers were fixed up to address the strings directly. The
    // original location inside g_pXbeHeader is overlapped by the generated PE
    // header (see EmuRepairHostPeHeader), so reading it here returned garbage
    // -- the "D3D" section-name test then always failed and LTCG titles
    // (Samurai Shodown V's D3D flip path) blocked forever in the vblank
    // KeWait the paced-satisfy path exists to release.
    const Xbe::Header* MemHeader = (const Xbe::Header*)g_pXbeHeader->dwBaseAddr;
    const Xbe::SectionHeader* Sections =
        (const Xbe::SectionHeader*)MemHeader->dwSectionHeadersAddr;
    if(!EmuIsReadableMemoryRange(
           Sections, MemHeader->dwSections * sizeof(Xbe::SectionHeader)))
    {
        return false;
    }

    for(ULONG Index = 0; Index < MemHeader->dwSections; Index++)
    {
        const Xbe::SectionHeader& Section = Sections[Index];
        if(!Section.dwFlags.bExecutable || Caller < Section.dwVirtualAddr ||
           Caller - Section.dwVirtualAddr >= Section.dwVirtualSize)
        {
            continue;
        }

        const char* Name = (const char*)Section.dwSectionNameAddr;
        return Name != NULL && EmuIsReadableMemoryRange(Name, 3) &&
               _strnicmp(Name, "D3D", 3) == 0;
    }

    return false;
}

// NVPERF attribution counters (defined in emulation_runtime.cpp).
extern std::atomic<cxbx::ProfileTime> g_EmuPerfWaitNs;
extern std::atomic<ULONG> g_EmuPerfWaitCalls;
extern std::atomic<ULONG> g_EmuPerfPacedSatisfies;
extern "C" bool EmuNv2aPerfEnabledC();

extern "C" NTSTATUS NTAPI EmuKeWaitForSingleObject(
    IN PVOID Object,
    IN ULONG WaitReason,
    IN UCHAR WaitMode,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();
    if(EmuSyncTraceEnabled())
    {
        static std::atomic<LONG> SingleCount{};
        const LONG Call = ++SingleCount;
        if(Call <= 20 || (static_cast<ULONG>(Call) & 0xFFFu) == 0)
        {
            const xboxkrnl::DISPATCHER_HEADER* Hdr =
                (const xboxkrnl::DISPATCHER_HEADER*)Object;
            printf("SYNC| ke-wait1 tid=0x%X object=%p type=%d signal=%ld timeout=%s "
                   "caller=0x%08lX (call %ld)\n",
                   cxbx::trace::HostThreadId(), Object,
                   (Hdr != NULL && EmuIsWritableMemoryRange((PVOID)Hdr, sizeof(*Hdr)))
                       ? (int)Hdr->Type
                       : -1,
                   (Hdr != NULL && EmuIsWritableMemoryRange((PVOID)Hdr, sizeof(*Hdr)))
                       ? (LONG)EmuDispatcher().Read(*Hdr)
                       : -1,
                   Timeout != NULL ? "finite" : "infinite",
                   (ULONG)(uintptr_t)__builtin_return_address(0), Call);
            fflush(stdout);
        }
    }

    // NVPERF attribution: how much wall the guest threads spend inside
    // dispatcher waits. A wait-heavy profile means the quarter-speed is
    // pacing/blocking, not compute. Instrumentation runs AFTER the FS swap so
    // its host calls see the Win32 thread state.
    const bool PerfWait = EmuNv2aPerfEnabledC();
    const cxbx::ProfileScope waitPerf(PerfWait, g_EmuPerfWaitNs);
    if(PerfWait)
    {
        ++g_EmuPerfWaitCalls;
    }

    xboxkrnl::DISPATCHER_HEADER* Header = (xboxkrnl::DISPATCHER_HEADER*)Object;
    const bool supported = Header != nullptr && EmuIsWritableMemoryRange(Header, sizeof(*Header)) &&
                           EmuDispatcher().Supports(*Header);
    const ULONG Caller = (ULONG)_ReturnAddress();
    DispatcherTrace trace;
    trace.Begin(cxbx::trace::WaitKind::Single, 1, Caller, Timeout, supported);
    if(trace.enabled && supported)
    {
        trace.Object(0, Header);
    }
    if(!supported)
    {
        // Preserve the legacy permissive result for dispatcher types that the
        // HLE does not model yet. Blocking an unknown object would introduce a
        // new indefinite hang without implementing its wake mechanism.
        trace.End(cxbx::trace::WaitResult::Fallback, STATUS_SUCCESS);
        EmuWaitForGuestResume();
        EmuSwapFS(); // Xbox FS
        return STATUS_SUCCESS;
    }

    const DWORD Started = cxbx::Milliseconds32();
    const bool DisplayWait = !Timeout && !Alertable && WaitMode == 1 && EmuNv2aRenderStarted();
    const bool D3dCaller = DisplayWait && EmuIsNativeD3dWaitCaller(Caller);
    const bool DisplayEvent = DisplayWait && WaitReason == 6 && Header->Type <= 1;
    const bool NativeD3dVblankWait = D3dCaller ||
                                     (DisplayEvent && g_EmuPacedDisplayEvent.load() == Object);

    const auto deadline = NativeD3dVblankWait
                              ? cxbx::kernel::WaitClock::now() + std::chrono::milliseconds(16)
                              : DispatcherDeadline(Timeout);
    const auto result = EmuDispatcher().Wait({ &Header, 1 }, cxbx::kernel::WaitMode::Any,
                                             deadline, ServiceDispatcherApcs, {}, EmuDispatcherSuspension());
    if(result >= 0)
    {
        EmuTraceDispatcherWait(cxbx::trace::Event::SyncWaitSatisfied, Started);
        trace.End(cxbx::trace::WaitResult::Satisfied, STATUS_SUCCESS, 0);
        EmuWaitForGuestResume();
        EmuSwapFS(); // Xbox FS
        return STATUS_SUCCESS;
    }

    // Pace native D3D waits here instead of running the guest ISR concurrently.
    if(NativeD3dVblankWait)
    {
        if(D3dCaller && DisplayEvent)
        {
            g_EmuPacedDisplayEvent.store(Object);
        }
        static std::atomic<LONG> PacedSatisfies{};
        const LONG Call = ++PacedSatisfies;
        ++g_EmuPerfPacedSatisfies;
        if(Call <= 4)
        {
            printf("EmuKrnl (0x%X): paced native-D3D vblank wait satisfied "
                   "(object=%p caller=0x%.08lX).\n",
                   cxbx::trace::HostThreadId(), Object, Caller);
            fflush(stdout);
        }
        EmuTraceDispatcherWait(cxbx::trace::Event::SyncWaitSatisfied, Started);
        trace.End(cxbx::trace::WaitResult::Paced, STATUS_SUCCESS, 0);
        EmuWaitForGuestResume();
        EmuSwapFS(); // Xbox FS
        return STATUS_SUCCESS;
    }

    EmuTraceDispatcherWait(cxbx::trace::Event::SyncWaitTimeout, Started);
    trace.End(cxbx::trace::WaitResult::Timeout, STATUS_TIMEOUT);
    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS
    return STATUS_TIMEOUT;
}
