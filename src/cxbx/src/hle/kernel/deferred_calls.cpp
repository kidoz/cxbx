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
#include "deferred_calls.h"
#include "guest_interrupt.h"
#include "guest_memory_range.h"
#include "win32/native_call.h"
#include <algorithm>
#include <cstdio>
#include <mutex>
#include <new>
#include <thread>

static thread_local UCHAR g_EmuCurrentIrql = 0;
static thread_local bool g_EmuExecutingDpc{};
static thread_local unsigned g_EmuInterruptDepth{};
static std::mutex g_DpcMutex;
static cxbx::kernel::DpcQueue<xboxkrnl::PKDPC> g_PendingDpcs;

EmuInterruptScope::EmuInterruptScope(UCHAR level)
    : previous(g_EmuCurrentIrql)
{
    g_EmuCurrentIrql = (std::max)(previous, level);
    ++g_EmuInterruptDepth;
}

EmuInterruptScope::~EmuInterruptScope()
{
    --g_EmuInterruptDepth;
    g_EmuCurrentIrql = previous;
}

extern "C" UCHAR NTAPI EmuKeGetCurrentIrql()
{
    return g_EmuCurrentIrql;
}

typedef VOID(NTAPI* EmuDeferredRoutine)(
    IN xboxkrnl::PKDPC Dpc,
    IN PVOID DeferredContext,
    IN PVOID SystemArgument1,
    IN PVOID SystemArgument2);

static bool EmuDpcRoutineLooksValid(xboxkrnl::PKDPC Dpc);

// Enter with host FS. A guest callback can queue another DPC, remove a
// queued one, or release its own storage. Never retain the queue lock
// across guest execution or touch the DPC after the call.
void EmuDispatchPendingDpc()
{
    while(!g_EmuInterruptDepth && !EmuGuestDpcActive())
    {
        xboxkrnl::PKDPC dpc;
        EmuDeferredRoutine routine;
        void* context;
        void* first;
        void* second;
        {
            const std::lock_guard lock(g_DpcMutex);
            dpc = g_PendingDpcs.Take(g_EmuCurrentIrql, g_EmuExecutingDpc, std::this_thread::get_id());
            if(!dpc)
            {
                return;
            }
            if(!EmuIsWritableMemoryRange(dpc, sizeof(*dpc)) || !dpc->Number)
            {
                continue;
            }
            dpc->Number = 0;
            if(!EmuDpcRoutineLooksValid(dpc))
            {
                continue;
            }
            routine = reinterpret_cast<EmuDeferredRoutine>(dpc->DeferredRoutine);
            context = dpc->DeferredContext;
            first = dpc->SystemArgument1;
            second = dpc->SystemArgument2;
        }
        const auto previous = g_EmuCurrentIrql;
        g_EmuExecutingDpc = true;
        g_EmuCurrentIrql = cxbx::kernel::DispatchLevel;
        EmuSwapFS();
        cxbx::platform::TryNativeCall([&]
                                      { routine(dpc, context, first, second); });
        EmuSwapFS();
        g_EmuCurrentIrql = previous;
        g_EmuExecutingDpc = false;
    }
}

bool EmuQueueDpc(xboxkrnl::PKDPC dpc, void* first, void* second)
{
    {
        const std::lock_guard lock(g_DpcMutex);
        if(!dpc || !EmuIsWritableMemoryRange(dpc, sizeof(*dpc)) || dpc->Number || !dpc->DeferredRoutine)
        {
            return false;
        }
        try
        {
            if(!g_PendingDpcs.Insert(dpc, std::this_thread::get_id()))
            {
                return false;
            }
        }
        catch(const std::bad_alloc&)
        {
            return false;
        }
        dpc->SystemArgument1 = first;
        dpc->SystemArgument2 = second;
        dpc->Number = 1;
    }
    EmuDispatchPendingDpc();
    return true;
}

// A DPC routine must look like guest code before it is called: a KDPC that was
// never KeInitializeDpc'd (or lives in freed/stack memory) carries a garbage
// DeferredRoutine, and calling it is a wild jump the crash dump attributes to
// nonsense (KOF2002's USB bring-up jumped onto its own stack this way).
static bool EmuDpcRoutineLooksValid(xboxkrnl::PKDPC Dpc)
{
    ULONG Routine = (ULONG)Dpc->DeferredRoutine;

    if(Routine >= 0x00010000 && Routine < 0x10000000)
    {
        return true;
    }

    printf("EmuKrnl (0x%X): *WARNING* skipping DPC 0x%.08lX with non-guest routine 0x%.08lX.\n",
           cxbx::trace::HostThreadId(), (ULONG)Dpc, Routine);
    fflush(stdout);
    return false;
}

extern "C" BOOLEAN NTAPI EmuKeInsertQueueDpc(xboxkrnl::PKDPC dpc, PVOID first, PVOID second)
{
    EmuSwapFS();
    const bool inserted = EmuQueueDpc(dpc, first, second);
    EmuSwapFS();
    return inserted;
}

extern "C" BOOLEAN NTAPI EmuKeIsExecutingDpc()
{
    return g_EmuExecutingDpc;
}

extern "C" UCHAR NTAPI EmuKeRaiseIrqlToDpcLevel()
{
    return EmuSetCurrentIrql(cxbx::kernel::DispatchLevel);
}

extern "C" UCHAR NTAPI EmuKeRaiseIrqlToSynchLevel()
{
    return EmuSetCurrentIrql(cxbx::kernel::DispatchLevel);
}

extern "C" BOOLEAN NTAPI EmuKeRemoveQueueDpc(xboxkrnl::PKDPC dpc)
{
    EmuSwapFS();
    bool removed;
    {
        const std::lock_guard lock(g_DpcMutex);
        removed = g_PendingDpcs.Remove(dpc);
        if(removed)
        {
            dpc->Number = 0;
        }
    }
    EmuSwapFS();
    return removed;
}

// ******************************************************************
// * 0x006B - KeInitializeDpc
// ******************************************************************
XBSYSAPI EXPORTNUM(107) VOID NTAPI xboxkrnl::KeInitializeDpc(
    KDPC* Dpc,
    PKDEFERRED_ROUTINE DeferredRoutine,
    PVOID DeferredContext)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): KeInitializeDpc\n"
               "(\n"
               "   Dpc                 : 0x%p\n"
               "   DeferredRoutine     : 0x%p\n"
               "   DeferredContext     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), Dpc, DeferredRoutine, DeferredContext);
    }
#endif

    {
        const std::lock_guard lock(g_DpcMutex);
        g_PendingDpcs.Remove(Dpc);
        Dpc->Number = 0;
        Dpc->DeferredRoutine = DeferredRoutine;
        Dpc->Type = DpcObject;
        Dpc->DeferredContext = DeferredContext;
    }

    EmuSwapFS(); // Xbox FS

    return;
}

UCHAR EmuSetCurrentIrql(UCHAR NewIrql)
{
    UCHAR PreviousIrql = g_EmuCurrentIrql;
    g_EmuCurrentIrql = NewIrql;
    return PreviousIrql;
}

extern "C" UCHAR __fastcall EmuKfRaiseIrql(UCHAR level)
{
    return EmuSetCurrentIrql(level);
}
