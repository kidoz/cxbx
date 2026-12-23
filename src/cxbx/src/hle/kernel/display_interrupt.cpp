#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "display_interrupt.h"
#include "../runtime/runtime_options.h"

#include <cstdio>
#include <mutex>

// ---------------------------------------------------------------------------
// Vertical-blank interrupt delivery
//
// A natively-running XDK title programs the NV2A directly and blocks in D3D's
// BlockUntilVerticalBlank until the display interrupt fires. Cxbx has no real
// GPU generating vblanks, so this thread synthesizes them: ~60x/second it raises
// the CRTC vblank in the NV2A model and invokes the guest's connected level-3
// ISR (guest code, hence the FS dance from PCSTProxy). The ISR acks the source
// and queues the DPC that signals the vblank event, releasing the render loop.
// ---------------------------------------------------------------------------
extern "C" void EmuNv2aRaiseVblank();
extern "C" void EmuNv2aAckVblank();
extern "C" void EmuNv2aEnableGpuInterrupts();
extern "C" int EmuNv2aVblankEnabled();

static bool g_EmuVblankThreadStarted = false;

bool EmuNativeVblankEnabled()
{
    char value[8] = {};
    return GetEnvironmentVariableA("CXBX_ENABLE_VBLANK", value, sizeof(value)) != 0
               ? value[0] != '0'
               : cxbx::runtime::Current().profile.nativeVblank;
}

extern "C" void EmuD3DVerticalBlankTick();

static DWORD WINAPI EmuVblankThread(LPVOID)
{
    EmuGenerateFS(g_pTLS, g_pTLSData);

    printf("EmuKrnl (0x%lX): vblank thread started.\n", GetCurrentThreadId());
    fflush(stdout);

    // Native display ISRs still require driver state that HLE may lack.
    // Registering a D3D callback alone must never opt into that path.
    const bool nativeInterrupts = EmuNativeVblankEnabled();
    for(;;)
    {
        // Align to the same 60 Hz clock as GetDisplayFieldStatus. If a
        // callback runs long, skip elapsed periods without a catch-up burst.
        auto now = GetTickCount64();
        const auto next = ((now * 60 / 1000 + 1) * 1000 + 59) / 60;
        // Sleep can return before the tick counter reaches the boundary.
        // A swap notification must arrive on a new display field.
        do
        {
            Sleep(static_cast<DWORD>(next - now));
            now = GetTickCount64();
        } while(now < next);
        EmuD3DVerticalBlankTick();
        if(!nativeInterrupts)
        {
            continue;
        }

        EmuKInterrupt* Interrupt = EmuDisplayInterrupt();
        if(Interrupt == NULL || !Interrupt->Connected || Interrupt->ServiceRoutine == NULL)
        {
            continue;
        }

        if(!EmuNv2aVblankEnabled())
        {
            continue;
        }

        // Hold off until render-state init is done (first pushbuffer submitted);
        // firing the ISR during early GPU init races the main thread and crashes.
        if(!EmuNv2aRenderStarted())
        {
            continue;
        }

        EmuNv2aRaiseVblank();

        EmuSwapFS(); // Xbox FS
        __try
        {
            Interrupt->ServiceRoutine(Interrupt, Interrupt->ServiceContext);
        }
        __except(EXCEPTION_EXECUTE_HANDLER)
        {
        }
        EmuSwapFS(); // Win2k/XP FS

        // The ISR acknowledges vblank out-of-band (legacy port I/O), so clear the
        // pending bit here; otherwise PMC_INTR_0 stays PCRTC-pending forever and
        // the title's interrupt state machine deadlocks.
        EmuNv2aAckVblank();

        // Re-enable PMC interrupts on the title's behalf: its vblank path masks
        // them and re-enables via a callback slot that is null in this HLE, so
        // without this its vblank-wait loop stays masked and never advances.
        EmuNv2aEnableGpuInterrupts();
    }

    return 0;
}

extern "C" void EmuStartVblankThread()
{
    static std::mutex startMutex;
    const std::lock_guard lock(startMutex);
    if(g_EmuVblankThreadStarted)
    {
        return;
    }

    HANDLE thread = CreateThread(nullptr, 0, EmuVblankThread, nullptr, 0, nullptr);
    if(thread == nullptr)
    {
        EmuWarning("Could not start vertical blank delivery (error %lu)", GetLastError());
        return;
    }
    CloseHandle(thread);
    g_EmuVblankThreadStarted = true;
}
