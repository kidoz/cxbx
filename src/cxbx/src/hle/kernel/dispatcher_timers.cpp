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
#include "deferred_calls.h"
#include "dispatcher_wait.h"
#include "guest_clock.h"
#include "interrupt_worker.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>

static std::mutex g_TimerMutex;
static std::condition_variable g_TimerChanged;
static cxbx::kernel::TimerQueue<xboxkrnl::PKTIMER, xboxkrnl::PKDPC> g_Timers;

extern "C" void EmuCrc32TraceRearm();
extern "C" void EmuDsoundSingletonKeepAlive();

static void EmuTimerDpcThread()
{
    using namespace std::chrono_literals;
    using cxbx::kernel::WaitClock;
    auto maintenance = WaitClock::now() + 10ms;
    for(;;)
    {
        if(WaitClock::now() >= maintenance)
        {
            EmuCrc32TraceRearm();
            EmuDsoundSingletonKeepAlive();
            maintenance = WaitClock::now() + 10ms;
        }

        xboxkrnl::PKDPC dpc;
        {
            std::unique_lock lock(g_TimerMutex);
            const auto entry = g_Timers.Take(WaitClock::now());
            auto* timer = entry.timer;
            if(!timer)
            {
                g_TimerChanged.wait_until(lock, (std::min)(maintenance, g_Timers.Next()));
                continue;
            }
            if(!EmuIsWritableMemoryRange(timer, sizeof(*timer)) || !timer->Header.Inserted)
            {
                g_Timers.Cancel(timer);
                continue;
            }
            timer->Header.Inserted = entry.period != 0;
            EmuDispatcher().Set(timer->Header);
            dpc = entry.callback;
        }
        if(dpc)
        {
            const auto ticks = static_cast<std::uint64_t>(cxbx::kernel::SystemTicks());
            EmuQueueDpc(dpc, reinterpret_cast<void*>(static_cast<ULONG>(ticks)),
                        reinterpret_cast<void*>(static_cast<ULONG>(ticks >> 32u)));
        }
    }
}

extern "C" void EmuStartTimerDpcThread()
{
    static cxbx::kernel::InterruptWorker worker;
    worker.Start("timer DPC", EmuTimerDpcThread);
}

extern "C" BOOLEAN NTAPI EmuKeCancelTimer(xboxkrnl::PKTIMER Timer)
{
    EmuSwapFS(); // Win2k/XP FS

    BOOLEAN WasInserted = FALSE;
    if(Timer != NULL && EmuIsWritableMemoryRange(Timer, sizeof(*Timer)))
    {
        const std::lock_guard lock(g_TimerMutex);
        WasInserted = g_Timers.Cancel(Timer);
        Timer->Header.Inserted = 0;
    }

    EmuSwapFS(); // Xbox FS

    return WasInserted;
}

// ******************************************************************
// * 0x0071 - KeInitializeTimerEx
// ******************************************************************
XBSYSAPI EXPORTNUM(113) VOID NTAPI xboxkrnl::KeInitializeTimerEx(
    IN PKTIMER Timer,
    IN TIMER_TYPE Type)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): KeInitializeTimerEx\n"
               "(\n"
               "   Timer               : 0x%p\n"
               "   Type                : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), Timer, Type);
    }
#endif

    {
        const std::lock_guard lock(g_TimerMutex);
        g_Timers.Cancel(Timer);
        Timer->Dpc = nullptr;
        Timer->Header.Type = Type + 8;
        Timer->Header.Inserted = 0;
        Timer->Header.Size = sizeof(*Timer) / sizeof(ULONG);
        EmuDispatcher().Reset(Timer->Header);
        Timer->TimerListEntry.Blink = NULL;
        Timer->TimerListEntry.Flink = NULL;
        Timer->Header.WaitListHead.Flink = &Timer->Header.WaitListHead;
        Timer->Header.WaitListHead.Blink = &Timer->Header.WaitListHead;
        Timer->DueTime.QuadPart = 0;
        Timer->Period = 0;
    }

    EmuSwapFS(); // Xbox FS

    return;
}

// Publish the deadline, callback and period together. A DPC-less timer
// still wakes waiters, and a one-shot rearm clears any previous period.
static BOOLEAN EmuArmTimer(xboxkrnl::PKTIMER timer, xboxkrnl::LARGE_INTEGER due, LONG period, xboxkrnl::PKDPC dpc)
{
    if(!timer || period < 0 || !EmuIsWritableMemoryRange(timer, sizeof(*timer)))
    {
        return FALSE;
    }
    bool previous;
    try
    {
        const std::lock_guard lock(g_TimerMutex);
        previous = g_Timers.Arm(timer, dpc, cxbx::kernel::WaitDeadline(due.QuadPart), static_cast<ULONG>(period));
        timer->DueTime.QuadPart = due.QuadPart;
        timer->Dpc = dpc;
        timer->Period = period;
        EmuDispatcher().Reset(timer->Header);
        timer->Header.Inserted = 1;
    }
    catch(const std::bad_alloc&)
    {
        return FALSE;
    }
    g_TimerChanged.notify_one();
    return previous;
}

// ******************************************************************
// * 0x0095 - KeSetTimer
// ******************************************************************
XBSYSAPI EXPORTNUM(149) xboxkrnl::BOOLEAN NTAPI xboxkrnl::KeSetTimer(
    IN PKTIMER Timer,
    IN LARGE_INTEGER DueTime,
    IN PKDPC Dpc OPTIONAL)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): KeSetTimer\n"
               "(\n"
               "   Timer               : 0x%p\n"
               "   DueTime             : 0x%I64X\n"
               "   Dpc                 : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), Timer, static_cast<unsigned long long>(DueTime.QuadPart), Dpc);
    }
#endif

    const auto WasInserted = EmuArmTimer(Timer, DueTime, 0, Dpc);

    EmuSwapFS(); // Xbox FS

    return WasInserted;
}

extern "C" xboxkrnl::BOOLEAN NTAPI EmuKeSetTimerEx(
    IN xboxkrnl::PKTIMER Timer,
    IN xboxkrnl::LARGE_INTEGER DueTime,
    IN LONG Period,
    IN xboxkrnl::PKDPC Dpc OPTIONAL)
{
    EmuSwapFS();
    const auto WasInserted = EmuArmTimer(Timer, DueTime, Period, Dpc);
    EmuSwapFS();
    return WasInserted;
}
