#include "emulation_runtime.h"
#include "win32/native_call.h"
#include "fs_emulation.h"
#include "device_interrupt.h"
#include "core/detached_thread.h"
#include "../runtime/usb_ohci.h"
#include "core/usb_options.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace
{
struct Device
{
    ULONG level;
    const char* option;
    bool started = false;
};

// Only the kernel owns the guest interrupt slots. Re-read the slot after
// host work so a disconnect during a poll does not leave a cached ISR.
void Service(ULONG level)
{
    auto* interrupt = EmuDeviceInterrupt(level);
    if(!interrupt || !interrupt->Connected || !interrupt->ServiceRoutine)
        return;
    EmuSwapFS();
    cxbx::platform::TryNativeCall([&]
                                  { interrupt->ServiceRoutine(interrupt, interrupt->ServiceContext); });
    EmuSwapFS();
}

DWORD WINAPI Deliver(void* context)
{
    const auto level = static_cast<Device*>(context)->level;
    const bool usb = level == EmuUsbInterruptLevel;
    const DWORD interval = usb ? (cxbx::usb::HidEnabled() ? 1 : 8) : 16;
    EmuGenerateFS(g_pTLS, g_pTLSData);
    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
        if(usb)
        {
            if(!EmuDeviceInterrupt(level))
                continue;
            EmuUsb0SignalInterrupt([]
                                   { Service(EmuUsbInterruptLevel); });
        }
        else
        {
            Service(level);
        }
    }
}
} // namespace

void EmuStartDeviceInterrupt(ULONG level)
{
    // Native USB and network ISRs expect initialized driver state. Keep
    // both opt-in and allow a later connect to retry a failed thread start.
    static Device devices[] = { { EmuUsbInterruptLevel, "CXBX_USB_IRQ" },
                                { EmuNvnetInterruptLevel, "CXBX_NVNET_IRQ" } };
    static std::mutex startMutex;
    for(auto& device : devices)
    {
        if(level != device.level || !std::getenv(device.option))
            continue;
        const std::lock_guard lock(startMutex);
        if(device.started)
            return;
        if(!cxbx::platform::StartDetachedThread(Deliver, &device))
        {
            EmuWarning("Could not start %s delivery", device.option);
            return;
        }
        device.started = true;
        printf("EmuKrnl: started %s delivery.\n", device.option);
        return;
    }
}
