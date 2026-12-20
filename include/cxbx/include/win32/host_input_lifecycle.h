// Host-input lifecycle access for runtime consumers.
#pragma once

namespace XTL
{

bool EmuDInputInit();
void EmuDInputCleanup();
void EmuDInputNotifyDeviceChange();

} // namespace XTL

namespace cxbx::platform
{

bool InitializeHostInput();
void ShutdownHostInput();
void NotifyHostInputDeviceChange();
void UpdateKeyboardPad(unsigned int key, bool pressed);
void ReleaseKeyboardPad();

} // namespace cxbx::platform
