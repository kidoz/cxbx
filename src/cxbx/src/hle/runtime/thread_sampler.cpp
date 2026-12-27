// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->thread_sampler.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#include "thread_sampler.h"

#include "emulation_runtime.h"
#include "guest_memory_range.h"
#include "core/detached_thread.h"
#include "core/environment.h"
#include "core/trace.h"
#include "win32/exception_dispatch.h"
#include "win32/native_call.h"
#include "win32/native_thread.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

// ******************************************************************
// * Guest thread stack sampler (CXBX_THREAD_SAMPLE_MS=<n>)
// ******************************************************************
// Every <n> milliseconds, suspend each other thread of this process just
// long enough to copy its context and EBP frame chain, resume everything,
// and only then print the symbolized stacks. This answers "which guest
// code is each thread actually running" (the class of question behind
// Samurai Shodown V's never-called XACTEngineDoWork) without an attached
// debugger.
//
// Lock safety: while any thread is suspended, the sampler performs no
// operation that can take a lock -- no printf, no allocation, nothing but
// raw Win32 calls and direct memory reads. Symbolization and printing run
// after every thread has been resumed; a target parked inside the CRT or
// loader lock would otherwise deadlock the sampler against its own output.
struct EmuThreadSample
{
    DWORD Tid;
    ULONG Eip;
    ULONG Frames[24];
    ULONG FrameCount;
    // Guest-image code addresses found by scanning the stack. The EBP chain
    // usually dies in host wait stubs (this build omits frame pointers), so
    // the chain alone cannot see where a parked guest thread came from; the
    // scan recovers its guest call sites.
    ULONG GuestHits[16];
    ULONG GuestHitCount;
};

static std::atomic<bool> g_EmuThreadSamplerStarted{};

// True when Address lands inside a guest section flagged executable. Xbox
// sections are largely RWX, so memory protection cannot distinguish code from
// data here -- the .data noise on every stack (packed RGB dwords are valid
// image-range values) made the scan useless with a range-only check.
static bool EmuThreadSampleGuestCodeAddress(ULONG Address)
{
    if(g_pXbeHeader == NULL ||
       Address < g_pXbeHeader->dwBaseAddr ||
       Address >= g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        return false;
    }

    // Cached executable ranges, built once from the shadow section table
    // (see EmuRepairHostPeHeader for why the base-header copy is the live
    // one). The .data/.data1 sections are skipped by NAME: Xbox sections are
    // largely RWX, so their executable flag is set even for pure data, and
    // .data is enormous -- packed RGB and size dwords on every stack drowned
    // the real code pointers until it was excluded.
    struct GuestRange
    {
        ULONG Start;
        ULONG End;
    };
    static GuestRange Ranges[32];
    static ULONG RangeCount = 0;

    if(RangeCount == 0)
    {
        const Xbe::Header* MemHeader = (const Xbe::Header*)g_pXbeHeader->dwBaseAddr;
        const Xbe::SectionHeader* Sections =
            (const Xbe::SectionHeader*)MemHeader->dwSectionHeadersAddr;
        const ULONG Count =
            MemHeader->dwSections < 32 ? MemHeader->dwSections : 32;
        for(ULONG i = 0; i < Count; ++i)
        {
            if(!Sections[i].dwFlags.bExecutable)
            {
                continue;
            }
            const char* Name = (const char*)Sections[i].dwSectionNameAddr;
            if(Name[0] == '.' && Name[1] == 'd' && Name[2] == 'a' &&
               Name[3] == 't' && Name[4] == 'a')
            {
                continue; // .data / .data1
            }

            Ranges[RangeCount].Start = Sections[i].dwVirtualAddr;
            Ranges[RangeCount].End =
                Sections[i].dwVirtualAddr + Sections[i].dwVirtualSize;
            ++RangeCount;
        }
    }

    for(ULONG i = 0; i < RangeCount; ++i)
    {
        if(Address >= Ranges[i].Start && Address < Ranges[i].End)
        {
            return true;
        }
    }
    return false;
}

// Name an address for the sampler print: guest-image offsets (resolvable to
// a section or symbol against the run's symbols.txt sidecar) vs host modules.
static const char* EmuThreadSampleSymbol(ULONG Address, char* Buffer, size_t BufferSize)
{
    if(g_pXbeHeader != NULL &&
       Address >= g_pXbeHeader->dwBaseAddr &&
       Address < g_pXbeHeader->dwBaseAddr + g_pXbeHeader->dwSizeofImage)
    {
        snprintf(Buffer, BufferSize, "guest+0x%.08lX",
                 Address - g_pXbeHeader->dwBaseAddr);
        return Buffer;
    }

    if(cxbx::platform::DescribeHostAddress(Address, Buffer, BufferSize) != NULL)
    {
        return Buffer;
    }

    snprintf(Buffer, BufferSize, "0x%.08lX", Address);
    return Buffer;
}

// Keep the handle alive until both the sampler and its recovery loop
// have finished with the same capture. Publish before suspending and
// clear only after resuming, outside the interval when a peer is parked.
using EmuCapture = std::shared_ptr<cxbx::platform::ThreadCapture>;
static std::atomic<EmuCapture> g_EmuThreadSampleVictim;
static std::atomic<bool> g_EmuThreadSamplerDisabled{};
static DWORD g_EmuThreadSampleSkip[16];
static std::atomic<LONG> g_EmuThreadSampleSkipCount{};
static std::atomic<LONG> g_EmuThreadSamplerGeneration{};

static bool EmuThreadSampleSkipped(DWORD Tid)
{
    const LONG Count = g_EmuThreadSampleSkipCount;
    for(LONG i = 0; i < Count && i < (LONG)(sizeof(g_EmuThreadSampleSkip) /
                                            sizeof(g_EmuThreadSampleSkip[0]));
        ++i)
    {
        if(g_EmuThreadSampleSkip[i] == Tid)
        {
            return true;
        }
    }
    return false;
}

static void EmuThreadSampleRead(DWORD Tid, EmuThreadSample* Out, const cxbx::X86ThreadContext& Context)
{
    Out->Tid = Tid;
    Out->Eip = (ULONG)Context.Eip;
    Out->FrameCount = 0;
    Out->GuestHitCount = 0;

    ULONG Ebp = (ULONG)Context.Ebp;
    while(Out->FrameCount < sizeof(Out->Frames) / sizeof(Out->Frames[0]))
    {
        // Optimized code can use EBP as a general register. Probing an
        // invalid frame with a direct read invokes the guest exception
        // handler while the sampled thread is still suspended.
        ULONG Frame[2];
        if(Ebp < Context.Esp || Ebp - Context.Esp > 0x00100000 ||
           !EmuReadMemory(reinterpret_cast<const void*>(Ebp), Frame, sizeof(Frame)))
        {
            break;
        }
        const ULONG NextEbp = Frame[0];
        const ULONG ReturnAddress = Frame[1];

        if(ReturnAddress == 0)
        {
            break;
        }
        Out->Frames[Out->FrameCount++] = ReturnAddress;

        if(NextEbp <= Ebp || (NextEbp - Ebp) > 0x00100000 || (NextEbp & 3u) != 0)
        {
            break;
        }
        Ebp = NextEbp;
    }

    // Stack scan for guest call sites: walk the dwords from ESP upward
    // and keep verified return addresses. A candidate must point into
    // executable guest sections AND be preceded by an E8 rel32 CALL
    // whose target is also guest code -- data dwords that merely fall in
    // the image range (packed RGB, sizes, ASCII) cannot fake a resolved
    // call site. Pure memory reads inside the guarded call, so still lock-safe
    // with the thread parked; the guard page (or the scan cap) ends the
    // walk. The LAST distinct hits are kept: scanning upward, the
    // highest addresses hold the oldest frames -- the guest-side code
    // this sampler exists to see, above the host wait stubs.
    const auto read = [&]
    {
        ULONG Found[48];
        ULONG FoundCount = 0;
        // Walk committed pages only: a guest stack's reservation extends
        // past its committed pages, and scanning into the uncommitted tail
        // faults. The fault would be survivable, but the emulator's
        // vectored handler claims host faults before the native call guard
        // and exits the sampler thread.
        ULONG Scan = Context.Esp & ~0xFFFu;
        const ULONG ScanEnd = Context.Esp + 0x2000; // 8 KiB above ESP
        while(Scan < ScanEnd)
        {
            MEMORY_BASIC_INFORMATION Info;
            if(VirtualQuery((LPCVOID)(uintptr_t)Scan, &Info, sizeof(Info)) !=
                   sizeof(Info) ||
               Info.State != MEM_COMMIT ||
               (Info.Protect & static_cast<DWORD>(PAGE_GUARD | PAGE_NOACCESS)) != 0)
            {
                break;
            }
            ULONG ChunkEnd = (ULONG)(uintptr_t)Info.BaseAddress +
                             (ULONG)Info.RegionSize;
            if(ChunkEnd > ScanEnd)
            {
                ChunkEnd = ScanEnd;
            }
            if(ChunkEnd <= Scan)
            {
                break;
            }
            while(Scan + sizeof(ULONG) <= ChunkEnd)
            {
                const ULONG Value = *(const ULONG*)(uintptr_t)Scan;
                Scan += sizeof(ULONG);
                if(!EmuThreadSampleGuestCodeAddress(Value) ||
                   Value < g_pXbeHeader->dwBaseAddr + 5)
                {
                    continue;
                }
                if(*(UCHAR*)(Value - 5) != 0xE8)
                {
                    continue;
                }
                const ULONG CallTarget =
                    Value + (ULONG) * (const LONG*)(Value - 4);
                if(!EmuThreadSampleGuestCodeAddress(CallTarget))
                {
                    continue;
                }

                bool Duplicate = false;
                for(ULONG i = 0; i < FoundCount; ++i)
                {
                    if(Found[i] == Value)
                    {
                        Duplicate = true;
                        break;
                    }
                }
                if(Duplicate)
                {
                    continue;
                }
                if(FoundCount < sizeof(Found) / sizeof(Found[0]))
                {
                    Found[FoundCount++] = Value;
                }
            }
        }

        const ULONG Keep = FoundCount > 16 ? FoundCount - 16 : 0;
        for(ULONG i = Keep; i < FoundCount; ++i)
        {
            Out->GuestHits[Out->GuestHitCount++] = Found[i];
        }
    };
    cxbx::platform::TryNativeCall(read);
}

static bool EmuThreadSampleCapture(DWORD tid, EmuThreadSample* out)
{
    EmuCapture capture;
    try
    {
        capture = std::make_shared<cxbx::platform::ThreadCapture>(tid);
    }
    catch(const std::bad_alloc&)
    {
        return false;
    }
    if(!*capture)
    {
        return false;
    }
    EmuCapture expected;
    if(!g_EmuThreadSampleVictim.compare_exchange_strong(expected, capture))
    {
        return false;
    }
    cxbx::X86ThreadContext context{};
    bool captured = false;
    const bool completed = cxbx::platform::TryNativeCall([&]
                                                         {
        if(capture->Begin(context))
        {
            EmuThreadSampleRead(tid, out, context);
            captured = true;
        } });
    const bool released = capture->Finish();
    expected = capture;
    g_EmuThreadSampleVictim.compare_exchange_strong(expected, {});
    return completed && captured && released;
}

static void EmuThreadSamplePrint(const EmuThreadSample* samples, ULONG count)
{
    printf("THREADS| sample threads=%lu\n", count);
    for(ULONG i = 0; i < count; ++i)
    {
        const EmuThreadSample* Sample = &samples[i];
        char Symbol[96];
        printf("THREADS| tid=0x%.08lX eip=0x%.08lX (%s) frames=%lu guest-hits=%lu\n",
               Sample->Tid, Sample->Eip,
               EmuThreadSampleSymbol(Sample->Eip, Symbol, sizeof(Symbol)),
               Sample->FrameCount, Sample->GuestHitCount);
        for(ULONG g = 0; g < Sample->GuestHitCount; ++g)
        {
            printf("THREADS|   guest=0x%.08lX (%s)\n", Sample->GuestHits[g],
                   EmuThreadSampleSymbol(Sample->GuestHits[g], Symbol, sizeof(Symbol)));
        }
        for(ULONG f = 0; f < Sample->FrameCount; ++f)
        {
            printf("THREADS|   ret=0x%.08lX (%s)\n", Sample->Frames[f],
                   EmuThreadSampleSymbol(Sample->Frames[f], Symbol, sizeof(Symbol)));
        }
    }
    fflush(stdout);
}

static void EmuThreadSampleAll(LONG generation)
{
    // A superseded sampler may still return from a native call. Keep its
    // output separate from the replacement's pass.
    EmuThreadSample samples[64];
    ULONG count = 0;

    // Bisection knob (CXBX_THREAD_SAMPLE_MAX=<n>): capture at most the first
    // <n> threads of the enumeration. A thread whose capture hangs the
    // sampler (observed on one title's thread set) can then be isolated by
    // halving <n>; 0 (default) samples everything.
    static LONG s_MaxThreads = -1;
    if(s_MaxThreads < 0)
    {
        char Value[16] = { 0 };
        s_MaxThreads = cxbx::platform::ReadEnvironment("CXBX_THREAD_SAMPLE_MAX", Value) != 0
                           ? (LONG)strtoul(Value, NULL, 0)
                           : 0;
    }

    cxbx::platform::ThreadSnapshot snapshot;
    if(!snapshot)
    {
        return;
    }

    // Diagnostic boundary: this line prints AFTER the snapshot and BEFORE the
    // first suspension. A log whose last sampler line is this one means the
    // hang is inside the capture loop (the next tid names the victim); a log
    // that simply stops between complete blocks means the snapshot itself
    // blocked.
    static LONG s_DebugThreads = -1;
    if(s_DebugThreads < 0)
    {
        char Value[8] = { 0 };
        s_DebugThreads = cxbx::platform::ReadEnvironment("CXBX_THREAD_SAMPLE_DEBUG", Value) != 0 ? 1 : 0;
    }
    printf("THREADS| pass begin%s\n", s_DebugThreads ? " (per-thread)" : "");
    fflush(stdout);

    while(const auto tid = snapshot.Next())
    {
        if(generation != g_EmuThreadSamplerGeneration || g_EmuThreadSamplerDisabled)
        {
            return;
        }
        if((s_MaxThreads > 0 && count >= static_cast<ULONG>(s_MaxThreads)) || count >= std::size(samples))
        {
            break;
        }
        if(EmuThreadSampleSkipped(tid))
        {
            continue;
        }
        if(s_DebugThreads)
        {
            printf("THREADS| capture tid=0x%.08lX\n", tid);
            fflush(stdout);
        }
        if(EmuThreadSampleCapture(tid, &samples[count]))
        {
            ++count;
        }
    }
    EmuThreadSamplePrint(samples, count);
}

static DWORD WINAPI EmuThreadSamplerThread(LPVOID)
{
    char Value[16] = { 0 };
    ULONG IntervalMs = 3000;
    if(cxbx::platform::ReadEnvironment("CXBX_THREAD_SAMPLE_MS", Value) != 0)
    {
        const ULONG Parsed = strtoul(Value, NULL, 0);
        // Floor the interval: suspending ~20 threads perturbs the guest, and
        // sub-second sampling drowned the log without adding coverage in
        // testing (the sampler itself went quiet at high rates).
        if(Parsed >= 500)
        {
            IntervalMs = Parsed;
        }
    }

    const LONG MyGeneration = g_EmuThreadSamplerGeneration;
    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(IntervalMs));

        // Each loop thread belongs to a generation; the watchdog bumps the
        // generation when a capture wedges, so this (or any stale) loop exits
        // and a fresh one takes over with the wedging thread skip-listed.
        if(g_EmuThreadSamplerGeneration != MyGeneration ||
           g_EmuThreadSamplerDisabled != 0)
        {
            printf("THREADS| sampler loop exiting (generation superseded).\n");
            fflush(stdout);
            return 0;
        }

        // A fault anywhere in the capture must not take the sampler down
        // permanently -- log it once and keep sampling.
        static std::atomic<unsigned> failures{};
        unsigned long fault{};
        if(!cxbx::platform::TryNativeCall([&]
                                          { EmuThreadSampleAll(MyGeneration); }, &fault))
        {
            if(++failures == 1)
            {
                printf("THREADS| sampler pass faulted (0x%08lX); continuing.\n",
                       (ULONG)fault);
            }
            fflush(stdout);
        }
    }
}

// If a capture stalls, cancel its own suspension and restart sampling
// without the stalled thread. Object identity disambiguates reused handles.
static DWORD WINAPI EmuThreadSamplerWatchdog(LPVOID)
{
    EmuCapture LastVictim;
    ULONG StuckChecks = 0;

    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));

        const auto victim = g_EmuThreadSampleVictim.load();
        if(!victim || victim != LastVictim)
        {
            LastVictim = victim;
            StuckChecks = 0;
            continue;
        }
        if(++StuckChecks < 6)
        {
            continue;
        }
        const DWORD WedgedTid = victim->id;
        if(!victim->Finish())
        {
            continue;
        }
        auto expected = victim;
        g_EmuThreadSampleVictim.compare_exchange_strong(expected, {});

        const LONG Count = g_EmuThreadSampleSkipCount;
        if(Count < (LONG)(sizeof(g_EmuThreadSampleSkip) /
                          sizeof(g_EmuThreadSampleSkip[0])))
        {
            g_EmuThreadSampleSkip[Count] = WedgedTid;
            ++g_EmuThreadSampleSkipCount;
            printf("THREADS| sampler wedged on tid 0x%.08lX; capture canceled, "
                   "thread skip-listed, restarting sampler loop.\n",
                   (ULONG)WedgedTid);
            fflush(stdout);

            ++g_EmuThreadSamplerGeneration;
            if(!cxbx::platform::StartDetachedThread(EmuThreadSamplerThread))
            {
                EmuWarning("Could not restart the guest thread sampler");
                return 0;
            }
        }
        else
        {
            g_EmuThreadSamplerDisabled = true;
            ++g_EmuThreadSamplerGeneration;
            printf("THREADS| skip list full; sampler giving up.\n");
            fflush(stdout);
            return 0;
        }

        // Keep watching the replacement loop.
        LastVictim.reset();
        StuckChecks = 0;
    }
}

void EmuStartThreadSampler()
{
    // Opt-in (CXBX_THREAD_SAMPLE_MS): suspending threads perturbs timing and
    // the print volume is high, so the sampler never runs by default.
    char Value[16] = { 0 };
    if(cxbx::platform::ReadEnvironment("CXBX_THREAD_SAMPLE_MS", Value) == 0)
    {
        return;
    }

    if(!g_EmuThreadSamplerStarted.exchange(true))
    {
        if(!cxbx::platform::StartDetachedThread(EmuThreadSamplerThread) ||
           !cxbx::platform::StartDetachedThread(EmuThreadSamplerWatchdog))
        {
            // The sampler must not suspend guests without watchdog recovery.
            g_EmuThreadSamplerDisabled = true;
            EmuWarning("Could not start the guest thread sampler");
            return;
        }
        printf("Emu (0x%X): guest thread sampler started.\n", cxbx::trace::HostThreadId());
        fflush(stdout);
    }
}
