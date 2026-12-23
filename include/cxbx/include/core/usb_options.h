#pragma once

#include <cstdlib>

namespace cxbx::usb
{
// The launcher chooses the RAM mapping before the guest starts. Freeze the
// same option in both processes before the first guest allocation.
inline bool HidEnabled()
{
    static const bool enabled = []
    {
        const auto* value = std::getenv("CXBX_USB_HID");
        return value && value[0] == '1' && value[1] == '\0';
    }();
    return enabled;
}
} // namespace cxbx::usb
