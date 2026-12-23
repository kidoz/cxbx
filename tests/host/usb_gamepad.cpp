#include "core/usb_gamepad.h"
#include <cstdio>

int main()
{
    using namespace cxbx::usb;
    static_assert(sizeof(HidDevice) == HidDevice[0]);
    static_assert(sizeof(HidConfiguration) == HidConfiguration[2]);
    static_assert(sizeof(HidReportDescriptor) == HidConfiguration[25]);
    static_assert(HidConfiguration[14] == 3 && HidConfiguration[29] == 0x81);
    static_assert(GamepadEndpoint(true, 1, 2) && GamepadEndpoint(false, 1, 2));
    static_assert(!GamepadEndpoint(true, 2, 1) && GamepadEndpoint(false, 2, 1));
    static_assert(!GamepadEndpoint(false, 2, 2) && !GamepadEndpoint(false, 1, 1));
    HidIdle idle{};
    HidReport input{};
    if(!idle.Due(input, 65534))
        return 3;
    idle.Delivered(input, 65534);
    if(idle.Due(input, 5000))
        return 4;
    idle.rate = 2;
    if(idle.Due(input, 5) || !idle.Due(input, 6))
        return 5;
    input[5] = 1;
    if(!idle.Due(input, 0))
        return 6;
    std::array<std::uint8_t, 20> xid{};
    if(HidInput(xid) != std::array<std::uint8_t, 6>{})
        return 1;
    xid[2] = 0xA5;
    xid[4] = 30;
    xid[5] = 31;
    xid[11] = 255;
    xid[13] = 0x80;
    xid[15] = 0x7F;
    xid[17] = 0xFF;
    xid[19] = 0x01;
    if(HidInput(xid) != std::array<std::uint8_t, 6>{ 0xA5, 0x82, 0x80, 0x7F, 0xFF, 1 })
        return 2;
    std::puts("HID descriptor sizes, analog thresholds and signed axes passed");
}
