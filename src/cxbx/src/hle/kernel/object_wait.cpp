#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}
#include <cstdio>
#include <cctype>

namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "io_completion.h"
#include "object_handles.h"
#include "object_wait.h"
#include <intrin.h>

// Opt-in guest sync-object audit (CXBX_SYNC_TRACE=1). One line per Nt-level
// object create/signal/wait with the guest caller, to answer "which handle is
// this thread parked on and who was supposed to signal it".
bool EmuSyncTraceEnabled()
{
    static const bool Enabled = []
    {
        char Buffer[8] = {};
        const ::DWORD Length =
            GetEnvironmentVariableA("CXBX_SYNC_TRACE", Buffer, sizeof(Buffer));
        return Length > 0 && Length < sizeof(Buffer) && Buffer[0] == '1';
    }();
    return Enabled;
}

static NTSTATUS SignalAndWait(HANDLE SignalHandle, HANDLE WaitHandle, BOOLEAN Alertable,
                              xboxkrnl::PLARGE_INTEGER Timeout)
{
    EmuSwapFS(); // Win2k/XP FS

    // Keep signal and wait atomic, with native absolute/relative NT deadlines
    // and distinct timeout, abandoned and APC return statuses.
    const NTSTATUS status = NtDll::NtSignalAndWaitForSingleObject(
        SignalHandle, WaitHandle, Alertable && EmuCanDeliverIoApc(),
        reinterpret_cast<NtDll::PLARGE_INTEGER>(Timeout));

    EmuSwapFS(); // Xbox FS

    return status;
}

extern "C" NTSTATUS NTAPI EmuNtSignalAndWaitForSingleObject(
    IN HANDLE SignalHandle,
    IN HANDLE WaitHandle,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout OPTIONAL)
{
    return SignalAndWait(SignalHandle, WaitHandle, Alertable, Timeout);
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
    return SignalAndWait(SignalHandle, WaitHandle, Alertable, Timeout);
}

extern "C" NTSTATUS NTAPI EmuNtWaitForMultipleObjectsEx(
    IN ULONG Count,
    IN HANDLE Handles[],
    IN ULONG WaitType,
    IN ULONG WaitMode,
    IN BOOLEAN Alertable,
    IN xboxkrnl::PLARGE_INTEGER Timeout OPTIONAL)
{
    (void)WaitMode;

    EmuSwapFS(); // Win2k/XP FS

    // Both kernels use WaitAll = 0 and WaitAny = 1. Preserve NT timeout
    // units, the signaled index, and timeout/abandoned/APC statuses.
    const NTSTATUS Status = NtDll::NtWaitForMultipleObjects(
        Count, Handles, WaitType, Alertable && EmuCanDeliverIoApc(),
        reinterpret_cast<NtDll::PLARGE_INTEGER>(Timeout));

    EmuSwapFS(); // Xbox FS

    return Status;
}

static NTSTATUS WaitOnGuestHandle(HANDLE handle, BOOLEAN alertable, NtDll::PLARGE_INTEGER timeout)
{
    if(handle == GetCurrentThread() || handle == GetCurrentProcess())
        return NtDll::NtWaitForSingleObject(handle, alertable, timeout);

    // A closed guest number can already name an unrelated host object.
    // Pin the published object across a concurrent close, then release the
    // table lock before blocking or delivering an APC that can re-enter us.
    HANDLE retained = nullptr;
    {
        const std::lock_guard lock(g_EmuGuestHandlesMutex);
        if(!EmuIsPublishedGuestHandleLocked(handle))
            return static_cast<NTSTATUS>(0xC0000008);
        const NTSTATUS status = NtDll::NtDuplicateObject(GetCurrentProcess(), handle, GetCurrentProcess(),
                                                         &retained, 0, 0, DUPLICATE_SAME_ACCESS);
        if(status != 0)
            return status;
    }
    const NTSTATUS status = NtDll::NtWaitForSingleObject(retained, alertable, timeout);
    NtDll::NtClose(retained);
    return status;
}

static NTSTATUS WaitForSingleObjectHost(HANDLE Handle, BOOLEAN Alertable, PVOID Timeout,
                                        void* caller, volatile LONG& WaitCount)
{
    LONG TraceCall = 0;
    if(EmuSyncTraceEnabled())
    {
        const LONG Call = InterlockedIncrement(&WaitCount);
        if(Call <= 400 || (Call & 0x3FF) == 0)
        {
            printf("SYNC| wait tid=0x%lX handle=0x%lX timeout=%s caller=0x%08lX (call %ld)\n",
                   GetCurrentThreadId(), (uint32)(uintptr_t)Handle,
                   Timeout != NULL ? "yes" : "inf",
                   (ULONG)(uintptr_t)caller, Call);
            fflush(stdout);
        }
        TraceCall = Call;
    }

    // Honor Alertable only outside an apc routine (APC_LEVEL serialization,
    // see NtUserIoApcDispatcher).
    const NTSTATUS ret = WaitOnGuestHandle(Handle, Alertable && EmuCanDeliverIoApc(), (NtDll::PLARGE_INTEGER)Timeout);

    if(TraceCall != 0)
    {
        printf("SYNC| wait-exit  tid=0x%lX handle=0x%lX status=0x%08lX (call %ld)\n",
               GetCurrentThreadId(), (uint32)(uintptr_t)Handle, (ULONG)ret, TraceCall);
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

    static volatile LONG waitCount = 0;
    const NTSTATUS ret = WaitForSingleObjectHost(Handle, Alertable, Timeout, _ReturnAddress(), waitCount);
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

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): NtWaitForSingleObjectEx\n"
               "(\n"
               "   Handle               : 0x%.08X\n"
               "   WaitMode             : 0x%.08X\n"
               "   Alertable            : 0x%.08X\n"
               "   Timeout              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Handle, WaitMode, Alertable, Timeout);
    }
#endif

    static volatile LONG waitCount = 0;
    const NTSTATUS ret = WaitForSingleObjectHost(Handle, Alertable, Timeout, _ReturnAddress(), waitCount);
    EmuSwapFS(); // Xbox FS

    return ret;
}
