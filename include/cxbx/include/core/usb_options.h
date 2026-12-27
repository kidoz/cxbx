#pragma once

#include "core/environment.h"

namespace cxbx::usb
{
// The launcher chooses the RAM mapping before the guest starts. Freeze the
// same option in both processes before the first guest allocation.
inline bool HidEnabled()
{
    static const bool enabled = []
    {
        char value[2]{};
        return cxbx::platform::ReadOption("CXBX_USB_HID", value) && value[0] == '1';
    }();
    return enabled;
}
} // namespace cxbx::usb
