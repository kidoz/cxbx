// SPDX-License-Identifier: MIT
#include "gamepad_backend.h"

// Keyboard and injected input remain available without a physical controller library.
namespace HostInput::backend
{
bool Initialize()
{
    return true;
}
bool AttachWindow(void*)
{
    return true;
}
void Discover(std::uint32_t)
{
}
std::uint32_t Poll(std::uint32_t, XInputGamepad&)
{
    return Disconnected;
}
std::uint32_t Rumble(std::uint32_t, std::uint16_t, std::uint16_t)
{
    return Disconnected;
}
void Shutdown()
{
}
} // namespace HostInput::backend
