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
#include "guest_memory_range.h"
#include "dispatcher_wait.h"
#include "object_wait.h"
#include "sync_trace.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <intrin.h>

using cxbx::kernel::SyncTrace;
using cxbx::trace::SyncOp;

struct EmuSimpleDispatcherObject
{
    xboxkrnl::DISPATCHER_HEADER Header;
    LONG Limit;
};

extern "C" VOID NTAPI EmuKeInitializeEvent(PVOID Event, ULONG Type, BOOLEAN State)
{
    void* CallerRet = __builtin_return_address(0);
    EmuSwapFS(); // Win2k/XP FS
    EmuInitializeDispatcherHeader((xboxkrnl::DISPATCHER_HEADER*)Event, (UCHAR)Type, State ? 1 : 0);
    SyncTrace::Change(SyncOp::EventCreate, _ReturnAddress(), Event, State);

    // The Ke* dispatcher objects are addressed by POINTER, not by handle, so the
    // handle-based SYNC lines above cannot name them. A title that parks on a
    // KeWaitForMultipleObjects object nobody signals (the EvolutionX dashboard
    // does) is only diagnosable by matching the waited-on address back to the
    // guest code that initialized it -- hence the caller here.
    if(EmuSyncTraceEnabled())
    {
        printf("SYNC| ke-init-event tid=0x%X object=%p type=%lu initial=%lu caller=0x%08lX\n",
               cxbx::trace::HostThreadId(), Event, Type, (ULONG)State, (ULONG)(uintptr_t)CallerRet);
        fflush(stdout);
    }

    EmuSwapFS(); // Xbox FS
}

extern "C" VOID NTAPI EmuKeInitializeMutant(PVOID Mutant, BOOLEAN InitialOwner)
{
    EmuSwapFS(); // Win2k/XP FS
    EmuInitializeDispatcherHeader((xboxkrnl::DISPATCHER_HEADER*)Mutant, 0x02, InitialOwner ? 0 : 1);
    EmuSwapFS(); // Xbox FS
}

extern "C" VOID NTAPI EmuKeInitializeSemaphore(PVOID Semaphore, LONG Count, LONG Limit)
{
    EmuSwapFS(); // Win2k/XP FS

    EmuSimpleDispatcherObject* Object = (EmuSimpleDispatcherObject*)Semaphore;
    if(Object != NULL && EmuIsWritableMemoryRange(Object, sizeof(*Object)))
    {
        EmuInitializeDispatcherHeader(&Object->Header, 0x05, Count);
        SyncTrace::Change(SyncOp::SemaphoreCreate, _ReturnAddress(), Semaphore, Count);
        Object->Limit = Limit;
    }

    EmuSwapFS(); // Xbox FS
}

// ******************************************************************
// * 0x0091 - KeSetEvent
// ******************************************************************
// Wake eligible dispatcher waiters and return the previous state.
extern "C" LONG NTAPI EmuKeSetEvent(PVOID Event, LONG Increment, UCHAR Wait)
{
    void* CallerRet = __builtin_return_address(0);
    EmuSwapFS(); // Win2k/XP FS

    LONG PreviousState = 0;
    xboxkrnl::DISPATCHER_HEADER* Header = (xboxkrnl::DISPATCHER_HEADER*)Event;

    if(Header != NULL && EmuIsWritableMemoryRange(Header, sizeof(*Header)))
    {
        PreviousState = EmuDispatcher().Set(*Header);
        SyncTrace::Change(SyncOp::SetEvent, _ReturnAddress(), Event, PreviousState);
    }

    static std::atomic_uint logged{};
    if(logged.load(std::memory_order_relaxed) < 4 && logged.fetch_add(1, std::memory_order_relaxed) < 4)
    {
        printf("EmuKrnl (0x%X): KeSetEvent(event=%p increment=%ld wait=%lu) previous=%ld.\n",
               cxbx::trace::HostThreadId(), Event, Increment, (ULONG)Wait, PreviousState);
        fflush(stdout);
    }

    if(EmuSyncTraceEnabled())
    {
        printf("SYNC| ke-set-event tid=0x%X object=%p previous=%ld caller=0x%08lX\n",
               cxbx::trace::HostThreadId(), Event, PreviousState, (ULONG)(uintptr_t)CallerRet);
        fflush(stdout);
    }

    EmuSwapFS(); // Xbox FS

    return PreviousState;
}

extern "C" LONG NTAPI EmuKePulseEvent(PVOID Event, LONG Increment, BOOLEAN Wait)
{
    EmuSwapFS(); // Win2k/XP FS

    LONG PreviousState = 0;
    xboxkrnl::DISPATCHER_HEADER* Header = (xboxkrnl::DISPATCHER_HEADER*)Event;
    if(Header != NULL && EmuIsWritableMemoryRange(Header, sizeof(*Header)))
    {
        PreviousState = EmuDispatcher().Set(*Header, true);
        SyncTrace::Change(SyncOp::PulseEvent, _ReturnAddress(), Event, PreviousState);
    }

    EmuSwapFS(); // Xbox FS

    return PreviousState;
}

extern "C" LONG NTAPI EmuKeReleaseMutant(PVOID Mutant, LONG Increment, BOOLEAN Abandoned, BOOLEAN Wait)
{
    EmuSwapFS(); // Win2k/XP FS

    LONG PreviousState = 0;
    xboxkrnl::DISPATCHER_HEADER* Header = (xboxkrnl::DISPATCHER_HEADER*)Mutant;
    if(Header != NULL && EmuIsWritableMemoryRange(Header, sizeof(*Header)))
    {
        PreviousState = Header->SignalState;
        Header->SignalState = 1;
    }

    EmuSwapFS(); // Xbox FS

    return PreviousState;
}

extern "C" LONG NTAPI EmuKeReleaseSemaphore(PVOID Semaphore, LONG Increment, LONG Adjustment, BOOLEAN Wait)
{
    EmuSwapFS(); // Win2k/XP FS

    LONG PreviousState = 0;
    EmuSimpleDispatcherObject* Object = (EmuSimpleDispatcherObject*)Semaphore;
    if(Object != NULL && EmuIsWritableMemoryRange(Object, sizeof(*Object)))
    {
        PreviousState = EmuDispatcher().Release(Object->Header, Adjustment, Object->Limit);
        SyncTrace::Change(SyncOp::ReleaseSemaphore, _ReturnAddress(), Semaphore, Adjustment);
    }

    EmuSwapFS(); // Xbox FS

    return PreviousState;
}

extern "C" LONG NTAPI EmuKeResetEvent(PVOID Event)
{
    EmuSwapFS(); // Win2k/XP FS

    LONG PreviousState = 0;
    xboxkrnl::DISPATCHER_HEADER* Header = (xboxkrnl::DISPATCHER_HEADER*)Event;
    if(Header != NULL && EmuIsWritableMemoryRange(Header, sizeof(*Header)))
    {
        PreviousState = EmuDispatcher().Reset(*Header);
        SyncTrace::Change(SyncOp::ClearEvent, _ReturnAddress(), Event, PreviousState);
    }

    EmuSwapFS(); // Xbox FS

    return PreviousState;
}

extern "C" LONG NTAPI EmuKeSetEventBoostPriority(PVOID Event, xboxkrnl::PKTHREAD Thread)
{
    return EmuKeSetEvent(Event, 0, FALSE);
}
