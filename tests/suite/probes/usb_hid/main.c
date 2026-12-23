// SPDX-License-Identifier: MIT
//
// usb_hid - USB HID enumeration over the raw OHCI stack (nxdk libusbohci), the
// exact path NestopiaX 1.0 nxdk uses for its gamepad. It brings up the host
// controller, connects the OHCI ISR, and pumps usbh_pooling_hubs() -- the app-
// side hub poll that resets a connected port and runs the enumeration control
// transfers -- watching for a HID device to appear on the root hub.
//
// Register the HID class after core initialization clears the driver table.

#include "xtest.h"
#include <windows.h>
#include <stdint.h>
#include <usbh_lib.h>
#include <usbh_hid.h>

static volatile int g_connects = 0;
static volatile int g_input;

static void on_input(struct usbhid_dev* device, uint16_t endpoint, int status, uint8_t* data, uint32_t length)
{
    (void)device;
    (void)endpoint;
    g_input = status == 0 && length == 6 && data[0] == 4 && data[1] == 1 ? 1 : -1;
}

static void on_connect(struct udev_t* udev, int param)
{
    (void)udev;
    (void)param;
    g_connects++;
}
static void on_disconnect(struct udev_t* udev, int param)
{
    (void)udev;
    (void)param;
}

int main(void)
{
    xt_begin("v1", "usb_hid");
    xt_note("USB HID enumeration via libusbohci (raw OHCI, NestopiaX 1.0 path)");
    xt_note("requires a modeled root-hub device + OHCI transfer execution");

    // Bring up the host controller + connect the OHCI interrupt (the ISR that
    // queues the DPC running the frame/done-queue processing).
    usbh_core_init();
    usbh_install_conn_callback((CONN_FUNC*)on_connect, (CONN_FUNC*)on_disconnect);
    usbh_hid_init();
    xt_check_bool("usb_hid.core_init", 1, 1); // reaching here = the stack initialized

    // Pump the hub poll (~2 s worth). This is where a connected port is reset
    // and the device is enumerated over control transfers.
    struct usbhid_dev* hid = NULL;
    int polls = 0;
    for(int i = 0; i < 500 && hid == NULL; i++)
    {
        usbh_pooling_hubs();
        polls++;
        hid = usbh_hid_get_device_list();
        Sleep(4);
    }

    xt_ev("usb_hid.polls=%d connects=%d hid_list=0x%08lX",
          polls, g_connects, (unsigned long)(uintptr_t)hid);
    xt_check_bool("usb_hid.device_enumerated", 1, hid != NULL);

    if(hid)
    {
        static uint8_t data[64];
        int length = usbh_hid_get_report_descriptor(hid, data, sizeof(data));
        xt_check_bool("usb_hid.descriptor", 1, length >= 6 && length <= 64 && data[3] == 5 && data[length - 1] == 0xC0);
        uint8_t rate = 0;
        xt_check_bool("usb_hid.set_idle", 1, usbh_hid_set_idle(hid, 0, 7) == 0);
        xt_check_bool("usb_hid.get_idle", 1, usbh_hid_get_idle(hid, 0, &rate) == 0 && rate == 7);
        length = usbh_hid_get_report(hid, RT_INPUT, 0, data, 6);
        xt_check_bool("usb_hid.buttons", 1, length == 6 && data[0] == 4 && data[1] == 1);
        int result = usbh_hid_start_int_read(hid, 0x81, on_input);
        for(int i = 0; result == 0 && !g_input && i < 250; ++i)
            Sleep(4);
        xt_check_bool("usb_hid.interrupt", 1, g_input == 1);
        if(result == 0)
            usbh_hid_stop_int_read(hid, 0x81);
    }
    usbh_core_deinit();
    return xt_end();
}
