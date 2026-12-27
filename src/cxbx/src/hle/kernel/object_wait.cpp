#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}
#include "core/trace.h"
#include "core/environment.h"
#include <atomic>
#include <cstdio>

#include "win32/native_sync.h"
#include "fs_emulation.h"
#include "io_completion.h"
#include "object_handles.h"
#include "guest_memory_range.h"
#include "object_wait.h"
#include "thread_suspend.h"
#include <intrin.h>

using cxbx::kernel::SyncTrace;
using cxbx::platform::NativeSync;
using cxbx::trace::SyncOp;
using cxbx::trace::SyncStage;

// Native NT validates the optional timeout. Do not fetch it a second time
// from guest memory just to distinguish a poll from a finite deadline.
static std::uint32_t WaitFlags(BOOLEAN alertable, const void* timeout, ULONG mode, ULONG type = 1)
{
    return (type == 1 ? 1u : 0u) | (alertable ? 2u : 0u) | (timeout ? 4u : 0u) | (mode << 8u);
}

// Opt-in guest sync-object audit (CXBX_SYNC_TRACE=1). One line per Nt-level
// object create/signal/wait with the guest caller, to answer "which handle is
// this thread parked on and who was supposed to signal it".
bool EmuSyncTraceEnabled()
{
    static const bool Enabled = []
    {
        char Buffer[8] = {};
        const ::DWORD Length =
            cxbx::platform::ReadEnvironment("CXBX_SYNC_TRACE", Buffer);
        return Length > 0 && Length < sizeof(Buffer) && Buffer[0] == '1';
    }();
    return Enabled;
}

// Resolve and retain all operands in one transaction. A concurrent close
// cannot change the wait set, and no lock spans a blocking call or an APC.
template <std::size_t capacity, class Operation>
static NTSTATUS WithWaitHandles(const HANDLE* guest, ULONG count, SyncTrace& trace, SyncStage& stage, Operation operation)
{
    if(count == 0 || count > capacity)
        return static_cast<NTSTATUS>(0xC000000D);
    struct Pins
    {
        HANDLE handles[capacity]{};
        std::shared_ptr<void> owners[capacity];
        ULONG size = 0;
        ~Pins()
        {
            while(size)
            {
                --size;
                if(!owners[size])
                    NativeSync{ handles[size] }.Close();
            }
        }
    } pins;
    {
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        for(ULONG i = 0; i < count; ++i)
        {
            const HANDLE handle = guest[i];
            std::uint32_t identity = 0;
            const HANDLE source = EmuWaitSourceLocked(handle, pins.owners[i], identity);
            trace.Operand(handle, identity);
            if(!source)
            {
                stage = SyncStage::Lookup;
                return static_cast<NTSTATUS>(0xC0000008);
            }
            if(pins.owners[i])
            {
                pins.handles[i] = source;
            }
            else
            {
                const NTSTATUS status = NativeSync{ source }.Duplicate(&pins.handles[i]);
                if(status != 0)
                {
                    stage = SyncStage::Pin;
                    return status;
                }
            }
            ++pins.size;
        }
    }
    stage = SyncStage::Native;
    return operation(pins.handles);
}

static NTSTATUS SignalAndWait(HANDLE SignalHandle, HANDLE WaitHandle, BOOLEAN Alertable,
                              xboxkrnl::PLARGE_INTEGER Timeout, SyncOp op, void* caller, ULONG mode)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();

    // Keep signal and wait atomic, with native absolute/relative NT deadlines
    // and distinct timeout, abandoned and APC return statuses.
    SyncTrace trace(op, caller, 2, WaitFlags(Alertable, Timeout, mode));
    auto stage = SyncStage::Validate;
    const HANDLE handles[] = { SignalHandle, WaitHandle };
    const auto wait = [&](HANDLE* pins)
    {
        return EmuWaitForThreadObjects(pins + 1, 1, false, Alertable && EmuCanDeliverIoApc(), Timeout, pins[0]);
    };
    const NTSTATUS status = WithWaitHandles<2>(handles, 2, trace, stage, wait);
    trace.End(stage, status);

    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS

    return status;
}

extern "C" NTSTATUS NTAPI EmuNtSignalAndWaitForSingleObject(
    IN HANDLE SignalHandle,
    IN HANDLE WaitHandle,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout OPTIONAL)
{
    return SignalAndWait(SignalHandle, WaitHandle, Alertable, Timeout, SyncOp::SignalWait, _ReturnAddress(), 0);
}

// 0x00E6 - NtSignalAndWaitForSingleObjectEx: as NtSignalAndWaitForSingleObject but
// with an explicit wait mode; atomically signals one object then waits on another.
extern "C" NTSTATUS NTAPI EmuNtSignalAndWaitForSingleObjectEx(
    IN HANDLE SignalHandle,
    IN HANDLE WaitHandle,
    IN UCHAR WaitMode,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout OPTIONAL)
{
    return SignalAndWait(SignalHandle, WaitHandle, Alertable, Timeout, SyncOp::SignalWaitEx, _ReturnAddress(), WaitMode);
}

extern "C" NTSTATUS NTAPI EmuNtWaitForMultipleObjectsEx(
    IN ULONG Count,
    IN HANDLE Handles[],
    IN ULONG WaitType,
    IN ULONG WaitMode,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout OPTIONAL)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();
    SyncTrace trace(SyncOp::WaitMultiple, _ReturnAddress(), Count, WaitFlags(Alertable, Timeout, WaitMode, WaitType));
    auto stage = SyncStage::Validate;

    // Both kernels use WaitAll = 0 and WaitAny = 1. Preserve NT timeout
    // units, the signaled index, and timeout/abandoned/APC statuses.
    NTSTATUS Status = static_cast<NTSTATUS>(0xC000000D);
    if(cxbx::kernel::ValidWaitSet(Count, WaitType))
    {
        Status = EmuStatusAccessViolation;
        if(EmuIsReadableMemoryRange(static_cast<const void*>(Handles), Count * sizeof(*Handles)))
        {
            const auto wait = [&](HANDLE* pins)
            {
                return EmuWaitForThreadObjects(pins, Count, WaitType == 0, Alertable && EmuCanDeliverIoApc(), Timeout);
            };
            Status = WithWaitHandles<MAXIMUM_WAIT_OBJECTS>(Handles, Count, trace, stage, wait);
        }
    }

    trace.End(stage, Status);
    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS

    return Status;
}

static NTSTATUS WaitForSingleObjectHost(HANDLE Handle, BOOLEAN Alertable, PVOID Timeout,
                                        void* caller, std::atomic<LONG>& WaitCount, SyncOp op, ULONG mode)
{
    SyncTrace trace(op, caller, 1, WaitFlags(Alertable, Timeout, mode));
    auto stage = SyncStage::Validate;
    LONG TraceCall = 0;
    if(EmuSyncTraceEnabled())
    {
        const LONG Call = ++WaitCount;
        if(Call <= 400 || (static_cast<ULONG>(Call) & 0x3FFu) == 0)
        {
            printf("SYNC| wait tid=0x%X handle=0x%lX timeout=%s caller=0x%08lX (call %ld)\n",
                   cxbx::trace::HostThreadId(), (uint32)(uintptr_t)Handle,
                   Timeout != NULL ? "yes" : "inf",
                   (ULONG)(uintptr_t)caller, Call);
            fflush(stdout);
        }
        TraceCall = Call;
    }

    // Honor Alertable only outside an apc routine (APC_LEVEL serialization,
    // see NtUserIoApcDispatcher).
    const auto wait = [&](HANDLE* pins)
    {
        return EmuWaitForThreadObjects(pins, 1, false, Alertable && EmuCanDeliverIoApc(), Timeout);
    };
    const NTSTATUS ret = WithWaitHandles<1>(&Handle, 1, trace, stage, wait);
    trace.End(stage, ret);

    if(TraceCall != 0)
    {
        printf("SYNC| wait-exit  tid=0x%X handle=0x%lX status=0x%08lX (call %ld)\n",
               cxbx::trace::HostThreadId(), (uint32)(uintptr_t)Handle, (ULONG)ret, TraceCall);
        fflush(stdout);
    }

    return ret;
}

// ******************************************************************
// * 0x00E9 - NtWaitForSingleObject
// ******************************************************************
XBSYSAPI EXPORTNUM(233) NTSTATUS NTAPI xboxkrnl::NtWaitForSingleObject(
    IN HANDLE Handle,
    IN BOOLEAN Alertable,
    IN PVOID Timeout)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();

    static std::atomic<LONG> waitCount{};
    const NTSTATUS ret = WaitForSingleObjectHost(Handle, Alertable, Timeout, _ReturnAddress(), waitCount, SyncOp::WaitSingle, 0);
    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS

    return ret;
}

// ******************************************************************
// * 0x00EA - NtWaitForSingleObjectEx
// ******************************************************************
XBSYSAPI EXPORTNUM(234) NTSTATUS NTAPI xboxkrnl::NtWaitForSingleObjectEx(
    IN HANDLE Handle,
    IN DWORD WaitMode,
    IN BOOLEAN Alertable,
    IN PLARGE_INTEGER Timeout)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuYieldGuestTurn();

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): NtWaitForSingleObjectEx\n"
               "(\n"
               "   Handle               : 0x%p\n"
               "   WaitMode             : 0x%.8lX\n"
               "   Alertable            : 0x%.08X\n"
               "   Timeout              : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), Handle, WaitMode, Alertable, Timeout);
    }
#endif

    static std::atomic<LONG> waitCount{};
    const NTSTATUS ret = WaitForSingleObjectHost(Handle, Alertable, Timeout, _ReturnAddress(), waitCount, SyncOp::WaitSingleEx, WaitMode);
    EmuWaitForGuestResume();
    EmuSwapFS(); // Xbox FS

    return ret;
}
