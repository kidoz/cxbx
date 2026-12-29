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
#include "core/environment.h"
#include "deferred_calls.h"
#include "device_interrupt.h"
#include "guest_interrupt.h"
#include "interrupt_worker.h"
#include "win32/native_call.h"
#include "../runtime/runtime_options.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

struct EmuInterruptLine
{
    std::recursive_mutex delivery;
    cxbx::kernel::InterruptSlot<EmuKInterrupt*> slot;
};

static std::array<EmuInterruptLine, cxbx::kernel::InterruptSlots> g_InterruptLines;

bool EmuHasInterrupt(ULONG level)
{
    if(level >= g_InterruptLines.size())
    {
        return false;
    }
    auto& line = g_InterruptLines[level];
    const std::lock_guard lock(line.delivery);
    return line.slot.object != nullptr;
}

static void* EmuInterruptContext(ULONG level)
{
    auto& line = g_InterruptLines[level];
    const std::lock_guard lock(line.delivery);
    return line.slot.object ? line.slot.object->ServiceContext : nullptr;
}

template <class Routine>
static void EmuRunInterruptRoutine(ULONG irql, Routine run)
{
    const EmuInterruptScope interrupt(static_cast<UCHAR>(irql));
    EmuSwapFS();
    cxbx::platform::TryNativeCall(run);
    EmuSwapFS();
}

// Serialize only this source with disconnect and KeSynchronizeExecution.
// An ISR can disconnect itself. Its deferred work runs after unlocking.
bool EmuDeliverInterrupt(ULONG level, void (*signal)())
{
    if(level >= g_InterruptLines.size())
    {
        return false;
    }
    auto& line = g_InterruptLines[level];
    {
        const std::lock_guard lock(line.delivery);
        auto* interrupt = line.slot.object;
        if(!interrupt || !interrupt->Connected || !interrupt->ServiceRoutine)
        {
            return false;
        }
        if(signal)
        {
            signal();
        }
        ++interrupt->ServiceCount;
        EmuRunInterruptRoutine(interrupt->Irql, [&]
                               { interrupt->ServiceRoutine(interrupt, interrupt->ServiceContext); });
    }
    EmuDispatchPendingDpc();
    return true;
}

XBSYSAPI EXPORTNUM(44) ULONG NTAPI xboxkrnl::HalGetInterruptVector(ULONG BusInterruptLevel, PUCHAR Irql)
{
    EmuSwapFS(); // Win2k/XP FS

    const ULONG Vector = cxbx::kernel::InterruptVector(BusInterruptLevel);
    if(Vector && Irql && EmuIsWritableMemoryRange(Irql, sizeof(*Irql)))
    {
        *Irql = cxbx::kernel::InterruptIrql(BusInterruptLevel);
    }

    printf("EmuKrnl (0x%X): HalGetInterruptVector level=0x%.08lX vector=0x%.08lX.\n",
           cxbx::trace::HostThreadId(), BusInterruptLevel, Vector);

    EmuSwapFS(); // Xbox FS

    return Vector;
}

// The APU/audio interrupt (bus levels 5/6) is edge-driven by buffer completion on
// real hardware; an audio-clocked title (e.g. FCEUltra) blocks in its init/main
// loop until its audio ISR runs. This HLE has no APU DMA to raise it, so synthesize
// it: once an audio-level interrupt is connected, fire its ServiceRoutine on a timer.
static const ULONG EmuAudioInterruptLevels[2] = { 5, 6 };

static bool EmuInterruptOption(const char* name)
{
    char value[2]{};
    return cxbx::platform::ReadEnvironment(name, value) != 0;
}

extern "C" void EmuAciSignalAudioInterrupt(); // emulation_runtime.cpp: raise GLOB_STA PCM-out status

static void EmuAudioInterruptThread()
{
    printf("EmuKrnl (0x%X): audio-interrupt thread started.\n", cxbx::trace::HostThreadId());
    fflush(stdout);

    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(8)); // ~125 Hz, roughly an APU buffer cadence

        for(const auto level : EmuAudioInterruptLevels)
        {
            EmuDeliverInterrupt(level, EmuAciSignalAudioInterrupt);
        }
    }
}

// AC97 bus-master DMA delivery: once a title sets a channel's run bit, tick the
// register-side DMA model (EmuAciDmaAdvance in emulation_runtime.cpp -- CIV/PICB/SR/GLOB_STA
// advancement) and deliver the buffer-completion interrupt to the connected
// audio-level ISR. Unlike the timer-based CXBX_APU_IRQ thread this only fires
// when the title actually programmed and ran a buffer queue, matching the
// edge-driven hardware behavior.
extern "C" int EmuAciDmaAdvance();

static void EmuAciDmaThread()
{
    printf("EmuKrnl (0x%X): AC97 DMA thread started.\n", cxbx::trace::HostThreadId());
    fflush(stdout);

    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5)); // ~200 Hz buffer cadence

        if(EmuAciDmaAdvance() == 0)
        {
            continue;
        }

        for(const auto level : EmuAudioInterruptLevels)
        {
            EmuDeliverInterrupt(level);
        }
    }
}

extern "C" void EmuAciStartDmaThread()
{
    if(!EmuInterruptOption("CXBX_AC97_DMA"))
    {
        return;
    }

    static cxbx::kernel::InterruptWorker worker;
    worker.Start("AC97 DMA", EmuAciDmaThread);
}

// Minimal APU voice-event model. Real hardware's voice processor takes voices
// off its lists (end of buffer, deactivate command) and raises the APU voice
// interrupt; DSOUND's ISR/DPC then runs HandleIdleVoice for each listed voice
// whose hardware voice-structure dword +4 has bit 23 clear, completing stops
// and stream packets. Without any of that, a title's stop path waits forever
// on DSBSTATUS_PLAYING (NestopiaX 1.3's ROM launch). Model the VP as draining
// instantly: every tick, clear the active bit of every voice structure (array
// = DSOUND m_ctxMemory[3].virt, located generically by the context-release
// patch), latch the voice-interrupt status, and fire the connected ISR.
extern "C" ULONG g_EmuDsoundApuContextTable; // emulation_runtime.cpp (pattern scan)
extern "C" void EmuApuRaiseVoiceInterrupt(); // emulation_runtime.cpp (ISTS latch)
extern "C" bool EmuApuRaiseIdleTrap(ULONG Voice);
extern "C" void EmuApuPublishBufferEvents();
extern "C" bool EmuApuPublishStreamEvents();
extern "C" ULONG EmuApuPendingVoices(ULONG Group);
extern "C" ULONG EmuApuReadInterruptStatus();             // emulation_runtime.cpp (ISTS peek, diagnostics)
extern "C" int EmuApuConsumeOffPendingVoice(ULONG Voice); // emulation_runtime.cpp (VP PIO capture)

static void EmuApuVoiceThread()
{
    printf("EmuKrnl (0x%X): APU voice-event thread started.\n", cxbx::trace::HostThreadId());
    fflush(stdout);

    const ULONG VoiceCount = 256;
    const ULONG VoiceStructBytes = 128;
    const ULONG VoiceActiveBit = 0x00800000; // struct dword +4, "on hardware"

    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        if(g_EmuDsoundApuContextTable == 0)
        {
            continue;
        }

        // The static m_ctxMemory table is refilled by every DirectSoundCreate,
        // but a client's notifier POINTER is captured at object creation --
        // a buffer created under an earlier DSound generation arms and reads
        // the OLD block while the table already names the new one. The old
        // allocations stay mapped (the release paths are neutralised), so
        // remember every voice-array / notifier-block base ever seen and
        // complete voice-off events in all of them.
        const int MaxGenerations = 8;
        static BYTE* VoiceArrays[MaxGenerations];
        static BYTE* NotifierBases[MaxGenerations];

        BYTE* CurrentVoiceArray = *(BYTE**)(g_EmuDsoundApuContextTable + 0x30);
        BYTE* CurrentNotifier = *(BYTE**)(g_EmuDsoundApuContextTable + 0x40);
        for(int Pass = 0; Pass < 2; Pass++)
        {
            BYTE** Table = Pass == 0 ? VoiceArrays : NotifierBases;
            BYTE* Value = Pass == 0 ? CurrentVoiceArray : CurrentNotifier;
            if(Value == NULL)
            {
                continue;
            }
            for(int i = 0; i < MaxGenerations; i++)
            {
                if(Table[i] == Value)
                {
                    break;
                }
                if(Table[i] == NULL)
                {
                    Table[i] = Value;
                    break;
                }
            }
        }

        // Complete exactly the voices the guest commanded off through the VP
        // PIO (voice number written to 0x20128): clear the hardware
        // voice-structure active bit and signal the voice's VOICE_OFF
        // notifier (16-byte entries; voice v's four event notifiers start at
        // index v*4+2, type 3 = voice off; status byte +0xF, 0x01 = signaled,
        // 0x80 = armed) -- in every remembered generation.
        // Remember every audio-level ServiceContext (APU instance) observed --
        // used below for DATA-ONLY voice->client lookups (never for calls;
        // stale instances' lists hold freed clients and calling through them
        // executes reused heap).
        static PVOID ApuContexts[8];
        {
            if(void* context = EmuInterruptContext(6))
            {
                for(int Slot = 0; Slot < 8; Slot++)
                {
                    if(ApuContexts[Slot] == context)
                    {
                        break;
                    }
                    if(ApuContexts[Slot] == NULL)
                    {
                        ApuContexts[Slot] = context;
                        break;
                    }
                }
            }
        }

        int Completed = 0;
        for(ULONG Voice = 0; Voice < VoiceCount; Voice++)
        {
            if(!EmuApuConsumeOffPendingVoice(Voice))
            {
                continue;
            }

            for(int i = 0; i < MaxGenerations; i++)
            {
                BYTE* VoiceArray = VoiceArrays[i];
                if(VoiceArray != NULL &&
                   EmuIsWritableMemoryRange(VoiceArray, VoiceCount * VoiceStructBytes))
                {
                    ULONG* Flags = (ULONG*)(VoiceArray + Voice * VoiceStructBytes + 4);
                    *Flags &= ~VoiceActiveBit;
                }

                BYTE* NotifierBase = NotifierBases[i];
                if(NotifierBase != NULL &&
                   EmuIsWritableMemoryRange(NotifierBase, (VoiceCount * 4 + 2) * 16))
                {
                    BYTE* Status = NotifierBase + (Voice * 4 + 2 + 3) * 16 + 0xF;
                    if(*Status == 0x80)
                    {
                        *Status = 0x01;
                    }
                }
            }

            // Direct completion, the write RemoveIdleVoice would perform: the
            // APU's voice->client table lives at apu+0x88 (HandleIdleVoice:
            // `mov ecx,[apu + voice*4 + 0x88]`). The KINTERRUPT ServiceContext
            // is NOT the apu base (census: apu 0x0109939C, ctx 0x010993B8 =
            // apu+0x1C), so probe both candidate bases and accept a client
            // only when its own voice-number word at +0xC matches. Clearing
            // the on/off-pending bits in the client's status word (+0x12)
            // ends the DSBSTATUS_PLAYING wait ((flags & 0x8001) == 0x8001 or
            // (flags & 3) == 3 per CMcpxBuffer::GetStatus).
            static int s_VoiceHitTrace = -1;
            if(s_VoiceHitTrace < 0)
            {
                s_VoiceHitTrace = cxbx::platform::HasEnvironment("CXBX_MMIO_TRACE") ? 1 : 0;
            }

            for(int Slot = 0; Slot < 8; Slot++)
            {
                BYTE* Context = (BYTE*)ApuContexts[Slot];
                if(Context == NULL)
                {
                    break;
                }

                for(int Base = 0; Base < 2; Base++)
                {
                    BYTE* Apu = Context - (Base == 0 ? 0 : 0x1C);
                    if(!EmuIsReadableMemoryRange(Apu + 0x88 + Voice * 4, 4))
                    {
                        continue;
                    }

                    BYTE* Client = *(BYTE**)(Apu + 0x88 + Voice * 4);
                    if(Client == NULL || !EmuIsWritableMemoryRange(Client + 0x12, 2) ||
                       !EmuIsReadableMemoryRange(Client + 0xC, 2) ||
                       *(USHORT*)(Client + 0xC) != (USHORT)Voice)
                    {
                        continue;
                    }

                    // Only complete clients whose deactivate is pending
                    // (bit15); a client still playing on another instance
                    // shares the voice number and must not be touched.
                    USHORT Before = *(USHORT*)(Client + 0x12);
                    if((Before & 0x8000u) == 0)
                    {
                        continue;
                    }

                    *(USHORT*)(Client + 0x12) &= ~0x8003u;

                    // Finish what RemoveIdleVoice would do: unlink the client
                    // from its service list (LIST_ENTRY at +0x4C) and clear
                    // the voice->client slot, so later interrupt walks never
                    // touch the client once the title frees it.
                    BYTE* Flink = *(BYTE**)(Client + 0x4C);
                    BYTE* Blink = *(BYTE**)(Client + 0x50);
                    if(Flink != NULL && Blink != NULL &&
                       EmuIsWritableMemoryRange(Flink + 4, 4) && EmuIsWritableMemoryRange(Blink, 4))
                    {
                        *(BYTE**)(Blink) = Flink;     // blink->Flink = flink
                        *(BYTE**)(Flink + 4) = Blink; // flink->Blink = blink
                        *(BYTE**)(Client + 0x4C) = Client + 0x4C;
                        *(BYTE**)(Client + 0x50) = Client + 0x4C;
                    }
                    *(BYTE**)(Apu + 0x88 + Voice * 4) = NULL;

                    if(s_VoiceHitTrace == 1)
                    {
                        printf("EmuKrnl: APUVOICE voice 0x%02lX apu=0x%p client=0x%p flags 0x%04X -> 0x%04X (unlinked)\n",
                               Voice, Apu, Client, Before, *(USHORT*)(Client + 0x12));
                        fflush(stdout);
                    }
                }
            }
            Completed++;
        }

        if(Completed == 0)
        {
            continue;
        }

        static int s_VoiceTraceEnabled = -1;
        if(s_VoiceTraceEnabled < 0)
        {
            s_VoiceTraceEnabled = cxbx::platform::HasEnvironment("CXBX_MMIO_TRACE") ? 1 : 0;
        }
        if(s_VoiceTraceEnabled == 1)
        {
            printf("EmuKrnl (0x%X): APUVOICE completing %d voice(s).\n",
                   cxbx::trace::HostThreadId(), Completed);

            // Name the instance the ISR will walk and whether its three
            // service lists hold any clients (LIST_ENTRY head at +0x488,
            // +0x490, +0x498; empty iff flink points back at the head).
            for(int i = 0; i < 2; i++)
            {
                const auto Ctx = reinterpret_cast<ULONG>(EmuInterruptContext(EmuAudioInterruptLevels[i]));
                if(Ctx == 0 || !EmuIsReadableMemoryRange((void*)(Ctx + 0x488), 0x18))
                {
                    printf("EmuKrnl: APUVOICE level %lu ctx=0x%.08lX (unreadable)\n",
                           EmuAudioInterruptLevels[i], Ctx);
                    continue;
                }
                printf("EmuKrnl: APUVOICE level %lu ctx=0x%.08lX lists %s/%s/%s\n",
                       EmuAudioInterruptLevels[i], Ctx,
                       *(ULONG*)(Ctx + 0x488) == Ctx + 0x488 ? "empty" : "live",
                       *(ULONG*)(Ctx + 0x490) == Ctx + 0x490 ? "empty" : "live",
                       *(ULONG*)(Ctx + 0x498) == Ctx + 0x498 ? "empty" : "live");
            }
            fflush(stdout);
        }

        EmuApuRaiseVoiceInterrupt();

        int Fired = 0;
        for(const auto level : EmuAudioInterruptLevels)
        {
            Fired += EmuDeliverInterrupt(level);
        }

        if(s_VoiceTraceEnabled == 1)
        {
            printf("EmuKrnl (0x%X): APUVOICE fired=%d ists=0x%.08lX\n",
                   cxbx::trace::HostThreadId(), Fired, EmuApuReadInterruptStatus());
            fflush(stdout);
        }
    }
}

extern "C" void EmuApuStartVoiceThread(bool EnableByDefault)
{
    if(cxbx::runtime::Current().profile.apuVoices)
    {
        return;
    }
    if(!EnableByDefault &&
       !EmuInterruptOption("CXBX_APU_VOICE"))
    {
        return;
    }

    static cxbx::kernel::InterruptWorker worker;
    worker.Start("APU voice-event", EmuApuVoiceThread);
}

static void EmuStartAudioInterruptThread()
{
    // Opt-in only: the synthesized APU interrupt fires an ISR asynchronously and
    // can deadlock a title against a DSOUND critical section (see the FCEUltra
    // trace). Gate it on its own env var, decoupled from CXBX_AUTOBOOT_ROM, so a
    // title can auto-boot a ROM without the async ISR. Leaves the probes alone.
    if(!EmuInterruptOption("CXBX_APU_IRQ"))
    {
        return;
    }

    static cxbx::kernel::InterruptWorker worker;
    worker.Start("audio-interrupt delivery", EmuAudioInterruptThread);
}

extern "C" volatile LONG g_EmuPhysTraceArmed;

extern "C" BOOLEAN NTAPI EmuKeConnectInterrupt(PVOID InterruptObject)
{
    EmuSwapFS(); // Win2k/XP FS

    BOOLEAN Connected = FALSE;
    EmuKInterrupt* Interrupt = (EmuKInterrupt*)InterruptObject;

    bool Writable = EmuIsWritableMemoryRange(Interrupt, sizeof(*Interrupt));
    ULONG Level = Writable ? Interrupt->BusInterruptLevel : 0xFFFFFFFF;
    if(Writable && Level < g_InterruptLines.size())
    {
        auto& line = g_InterruptLines[Level];
        const std::lock_guard lock(line.delivery);
        if(Interrupt->ServiceRoutine && !Interrupt->Connected && line.slot.Connect(Interrupt))
        {
            Interrupt->Connected = TRUE;
            Connected = TRUE;
        }
    }

    printf("EmuKrnl (0x%X): KeConnectInterrupt interrupt=0x%.08lX level=0x%lX connected=%lu.\n",
           cxbx::trace::HostThreadId(), (ULONG)InterruptObject, Level, (ULONG)Connected);

    if(Connected && Level == EmuDisplayInterruptLevel && EmuNativeVblankEnabled())
    {
        EmuStartVblankThread();
    }

    if(Connected)
    {
        EmuStartDeviceInterrupt(Level);
    }

    if(Connected && (Level == EmuAudioInterruptLevels[0] || Level == EmuAudioInterruptLevels[1]))
    {
        EmuStartAudioInterruptThread();
    }

    if(Connected && Level == EmuUsbInterruptLevel)
    {
        // Arm the physical-access EIP trace for the USB-init window (opt-in):
        // the current KOF2002 wild-jump lands on the stack right after the
        // title enables OHCI interrupts, and the access trail names the last
        // guest function on the way in.
        if(EmuInterruptOption("CXBX_USB_PHYS_TRACE"))
        {
            g_EmuPhysTraceArmed = 1;
        }
    }

    EmuSwapFS(); // Xbox FS

    return Connected;
}

// ******************************************************************
// * 0x0064 - KeDisconnectInterrupt
// ******************************************************************
// Detach a previously connected interrupt. Left a PANIC stub, nxdk pbkit's call
// (with a 1-pointer __stdcall arg) fell through the argument-less unimplemented
// trampoline, which cleaned zero stack args and left the caller's frame skewed
// -- corrupting ESP so the caller returned to garbage. Implementing it with the
// correct signature keeps the stack balanced (and actually detaches).
extern "C" BOOLEAN NTAPI EmuKeDisconnectInterrupt(PVOID InterruptObject)
{
    EmuSwapFS(); // Win2k/XP FS

    BOOLEAN WasConnected = FALSE;
    EmuKInterrupt* Interrupt = (EmuKInterrupt*)InterruptObject;

    if(EmuIsWritableMemoryRange(Interrupt, sizeof(*Interrupt)) &&
       Interrupt->BusInterruptLevel < g_InterruptLines.size())
    {
        auto& line = g_InterruptLines[Interrupt->BusInterruptLevel];
        const std::lock_guard lock(line.delivery);
        if(line.slot.Disconnect(Interrupt))
        {
            Interrupt->Connected = FALSE;
            WasConnected = TRUE;
        }
    }

    printf("EmuKrnl (0x%X): KeDisconnectInterrupt interrupt=0x%.08lX was=%lu.\n",
           cxbx::trace::HostThreadId(), (ULONG)InterruptObject, (ULONG)WasConnected);

    EmuSwapFS(); // Xbox FS

    return WasConnected;
}

extern "C" VOID NTAPI EmuKeInitializeInterrupt(PVOID InterruptObject, PVOID ServiceRoutine, PVOID ServiceContext,
                                               ULONG Vector, ULONG Irql, ULONG InterruptMode, BOOLEAN ShareVector)
{
    EmuSwapFS(); // Win2k/XP FS

    EmuKInterrupt* Interrupt = (EmuKInterrupt*)InterruptObject;
    if(EmuIsWritableMemoryRange(Interrupt, sizeof(*Interrupt)))
    {
        // Some titles initialize an already connected object again during
        // audio setup. Retire its old registration before reusing storage.
        const auto oldLevel = Interrupt->BusInterruptLevel;
        if(oldLevel < g_InterruptLines.size())
        {
            auto& line = g_InterruptLines[oldLevel];
            const std::lock_guard lock(line.delivery);
            line.slot.Disconnect(Interrupt);
        }
        Interrupt->ServiceRoutine = (EmuInterruptServiceRoutine)ServiceRoutine;
        Interrupt->ServiceContext = ServiceContext;
        Interrupt->BusInterruptLevel = cxbx::kernel::BusLevel(Vector);
        Interrupt->Irql = Irql;
        Interrupt->Connected = FALSE;
        Interrupt->ShareVector = ShareVector;
        Interrupt->Mode = static_cast<UCHAR>(InterruptMode);
        Interrupt->ServiceCount = 0;
        memset(Interrupt->DispatchCode, 0, sizeof(Interrupt->DispatchCode));
    }

    printf("EmuKrnl (0x%X): KeInitializeInterrupt interrupt=0x%.08lX vector=0x%.08lX irql=0x%.08lX.\n",
           cxbx::trace::HostThreadId(), (ULONG)InterruptObject, Vector, Irql);

    EmuSwapFS(); // Xbox FS
}

// Native DSOUND 5455 owns both the voice slots and their free counts.
// Deliver requested idle traps on the guest CPU after its list updates.
// Running the ISR on a separate host thread can race these updates.
void EmuServiceApuIdleTraps()
{
    if(!cxbx::runtime::Current().profile.apuVoices)
    {
        return;
    }
    // A guest ISR can itself lower IRQL. Avoid recursive idle traps.
    static std::atomic_flag servicing{};
    if(!EmuHasInterrupt(5) || servicing.test_and_set())
    {
        return;
    }
    EmuApuPublishBufferEvents();
    if(EmuApuPublishStreamEvents())
    {
        EmuDeliverInterrupt(5);
    }
    for(ULONG group = 0; group < 8; ++group)
    {
        ULONG pending = EmuApuPendingVoices(group);
        for(ULONG voice = group * 32; pending; ++voice, pending >>= 1u)
        {
            if((pending & 1u) && EmuApuConsumeOffPendingVoice(voice) && EmuApuRaiseIdleTrap(voice))
            {
                EmuDeliverInterrupt(5);
            }
        }
    }
    servicing.clear();
}

// KeSynchronizeExecution shares the source lock and IRQL with the ISR.
typedef xboxkrnl::BOOLEAN(NTAPI* EmuSynchronizeRoutine)(PVOID SynchronizeContext);
extern "C" xboxkrnl::BOOLEAN NTAPI EmuKeSynchronizeExecution(
    PVOID Interrupt,
    PVOID SynchronizeRoutine,
    PVOID SynchronizeContext)
{
    if(SynchronizeRoutine == NULL)
    {
        return FALSE;
    }

    EmuSwapFS();
    xboxkrnl::BOOLEAN Result = FALSE;
    auto* interrupt = static_cast<EmuKInterrupt*>(Interrupt);
    if(interrupt && EmuIsReadableMemoryRange(interrupt, sizeof(*interrupt)) &&
       interrupt->BusInterruptLevel < g_InterruptLines.size())
    {
        auto& line = g_InterruptLines[interrupt->BusInterruptLevel];
        const std::lock_guard lock(line.delivery);
        EmuRunInterruptRoutine(interrupt->Irql, [&]
                               { Result = reinterpret_cast<EmuSynchronizeRoutine>(SynchronizeRoutine)(SynchronizeContext); });
    }
    EmuDispatchPendingDpc();
    EmuSwapFS();
    return Result;
}
