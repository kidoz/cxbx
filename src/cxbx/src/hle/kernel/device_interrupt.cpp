#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "device_interrupt.h"
#include "../runtime/usb_ohci.h"
#include "core/usb_options.h"

#include <cstdio>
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
    __try
    {
        interrupt->ServiceRoutine(interrupt, interrupt->ServiceContext);
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
    }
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
        Sleep(interval);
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
        if(level != device.level || !GetEnvironmentVariableA(device.option, nullptr, 0))
            continue;
        const std::lock_guard lock(startMutex);
        if(device.started)
            return;
        HANDLE thread = CreateThread(nullptr, 0, Deliver, &device, 0, nullptr);
        if(!thread)
        {
            EmuWarning("Could not start %s delivery (error %lu)", device.option, GetLastError());
            return;
        }
        device.started = true;
        CloseHandle(thread);
        printf("EmuKrnl: started %s delivery.\n", device.option);
        return;
    }
}
