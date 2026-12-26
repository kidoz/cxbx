// Host-input lifecycle access for runtime consumers.
#include "host_input_lifecycle.h"
#include "core/host_input.h"

namespace cxbx::platform
{

bool InitializeHostInput()
{
    return XTL::EmuDInputInit();
}

void ShutdownHostInput()
{
    XTL::EmuDInputCleanup();
}

void NotifyHostInputDeviceChange()
{
    XTL::EmuDInputNotifyDeviceChange();
}

void UpdateKeyboardPad(unsigned int key, bool pressed)
{
    HostInput::SetKeyboardKey(key, pressed);
}

void ReleaseKeyboardPad()
{
    HostInput::ReleaseKeyboardKeys();
}

} // namespace cxbx::platform
