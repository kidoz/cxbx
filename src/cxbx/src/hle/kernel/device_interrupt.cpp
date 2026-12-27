#include "emulation_runtime.h"
#include "interrupt_worker.h"
#include "device_interrupt.h"
#include "../runtime/usb_ohci.h"
#include "core/usb_options.h"

#include <chrono>
#include <cstdlib>
#include <thread>

namespace
{
struct Device
{
    ULONG level;
    const char* option;
    cxbx::kernel::InterruptWorker worker{};
};

void Deliver(ULONG level)
{
    const bool usb = level == EmuUsbInterruptLevel;
    const auto interval = usb ? (cxbx::usb::HidEnabled() ? 1 : 8) : 16;
    for(;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
        if(usb)
        {
            if(!EmuHasInterrupt(level))
            {
                continue;
            }
            EmuUsb0SignalInterrupt([]
                                   { EmuDeliverInterrupt(EmuUsbInterruptLevel); });
        }
        else
        {
            EmuDeliverInterrupt(level);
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
    for(auto& device : devices)
    {
        if(level != device.level || !std::getenv(device.option))
        {
            continue;
        }
        device.worker.Start(device.option, [level]
                            { Deliver(level); });
        return;
    }
}
