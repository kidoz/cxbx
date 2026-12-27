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
#include "thread_suspend.h"
#include "object_manager.h"
#include "win32/native_thread.h"
#include "win32/guest_entry.h"
#include <cstdio>
#include <mutex>

namespace
{
constexpr NTSTATUS SuspendCountExceeded = static_cast<NTSTATUS>(0xC000004Au);
constexpr NTSTATUS InvalidHandle = static_cast<NTSTATUS>(0xC0000008u);

enum class ThreadApi
{
    Ke,
    Nt
};

NTSTATUS Resume(HANDLE handle, PULONG previous, ThreadApi api)
{
    const std::lock_guard lock(g_EmuThreads.mutex);
    auto& state = EmuThreadSuspendStateForHandleLocked(handle);
    const auto count = state.LogicalCount;
    const bool resumed = EmuResumeThreadState(handle, state);
    EmuTraceSuspendLocked(api == ThreadApi::Ke ? "Ke-resume" : "Nt-resume",
                          cxbx::platform::NativeThread{ handle }.Id(), state);
    if(previous)
    {
        *previous = count;
    }
    return resumed ? NTSTATUS{} : InvalidHandle;
}

NTSTATUS Suspend(HANDLE handle, PULONG previous, ThreadApi api)
{
    std::unique_lock lock(g_EmuThreads.mutex);
    auto& state = EmuThreadSuspendStateForHandleLocked(handle);
    // A self-suspending thread publishes the count before it parks.
    if(previous)
    {
        *previous = state.LogicalCount;
    }
    if(state.LogicalCount >= 0x7F)
    {
        return SuspendCountExceeded;
    }
    const auto id = cxbx::platform::NativeThread{ handle }.Id();
    if(id == cxbx::platform::NativeThread::CurrentId())
    {
        EmuTraceSuspendLocked(api == ThreadApi::Ke ? "Ke-self<" : "Nt-self<", id, state);
        state.SuspendSelf(lock);
        EmuTraceSuspendLocked(api == ThreadApi::Ke ? "Ke-self>" : "Nt-self>", id, state);
    }
    else
    {
        EmuSuspendOtherThread(handle, state);
        EmuTraceSuspendLocked(api == ThreadApi::Ke ? "Ke-susp" : "Nt-susp", id, state);
        if(state.Wait == EmuThreadSuspendState::WaitState::NativeSlice)
        {
            EmuWaitForNativeWithdrawal(id, lock);
        }
    }
    return STATUS_SUCCESS;
}
} // namespace

extern "C" ULONG NTAPI EmuKeResumeThread(xboxkrnl::PKTHREAD Thread)
{
    EmuSwapFS();
    ULONG previous = 0;
    if(HANDLE handle = EmuReferencedThreadHandle(Thread))
    {
        Resume(handle, &previous, ThreadApi::Ke);
    }
    EmuSwapFS();
    return previous;
}

// KeAlertResumeThread shares the resume path until waits support alerts.
extern "C" ULONG NTAPI EmuKeAlertResumeThread(xboxkrnl::PKTHREAD Thread)
{
    return EmuKeResumeThread(Thread);
}

// 0x005D - KeAlertThread: mark a thread alerted for the given mode. Our waits are
// not alert-driven, so report "was not previously alerted".
extern "C" BOOLEAN NTAPI EmuKeAlertThread(xboxkrnl::PKTHREAD Thread, UCHAR AlertMode)
{
    return FALSE;
}

// 0x005E - KeBoostPriorityThread: a transient scheduler priority boost. The host
// scheduler owns thread priorities here, so this is advisory only.
extern "C" VOID NTAPI EmuKeBoostPriorityThread(xboxkrnl::PKTHREAD Thread, LONG Increment)
{
}

extern "C" ULONG NTAPI EmuKeSuspendThread(xboxkrnl::PKTHREAD Thread)
{
    EmuSwapFS(); // Win2k/XP FS

    ULONG previous = 0;
    const auto handle = EmuReferencedThreadHandle(Thread);
    const auto status = handle ? Suspend(handle, &previous, ThreadApi::Ke) : InvalidHandle;
    EmuSwapFS();
    if(status == SuspendCountExceeded)
    {
        cxbx::platform::RaiseGuestStatus(status, __builtin_frame_address(0));
    }
    return previous;
}

XBSYSAPI EXPORTNUM(224) NTSTATUS NTAPI xboxkrnl::NtResumeThread(
    IN HANDLE ThreadHandle,
    OUT PULONG PreviousSuspendCount)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): NtResumeThread\n"
               "(\n"
               "   ThreadHandle         : 0x%p\n"
               "   PreviousSuspendCount : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), ThreadHandle, PreviousSuspendCount);
    }
#endif

    const auto ret = EmuIsValidHostThread(ThreadHandle)
                         ? Resume(ThreadHandle, PreviousSuspendCount, ThreadApi::Nt)
                         : InvalidHandle;
    EmuSwapFS(); // Xbox FS

    return ret;
}

// ******************************************************************
// * 0x00E7 - NtSuspendThread
// ******************************************************************
extern "C" NTSTATUS NTAPI EmuNtSuspendThread(
    IN HANDLE ThreadHandle,
    OUT PULONG PreviousSuspendCount)
{
    EmuSwapFS(); // Win2k/XP FS

    const auto ret = EmuIsValidHostThread(ThreadHandle)
                         ? Suspend(ThreadHandle, PreviousSuspendCount, ThreadApi::Nt)
                         : InvalidHandle;
    EmuSwapFS(); // Xbox FS

    return ret;
}
