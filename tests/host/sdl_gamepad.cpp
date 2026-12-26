// SPDX-License-Identifier: MIT
#include "core/host_input.h"
#include <SDL3/SDL.h>
#include <bit>
#include <cstdio>

namespace
{
bool SDLCALL Rumble(void* data, Uint16 left, Uint16 right)
{
    *static_cast<bool*>(data) = left == 123 && right == 456;
    return true;
}

int CheckController()
{
    const auto original = HostInput::GetConnectionSnapshot(true, true).currentMask;
    if(std::popcount(original) == HostInput::MaxPorts)
    {
        return 77; // No free port for the virtual controller.
    }
    static bool rumble = false;
    SDL_VirtualJoystickDesc desc{};
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.userdata = &rumble;
    desc.Rumble = Rumble;
    const auto id = SDL_AttachVirtualJoystick(&desc);
    auto* joystick = SDL_OpenJoystick(id);
    if(!joystick || !SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_SOUTH, true) ||
       !SDL_SetJoystickVirtualButton(joystick, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, true) ||
       !SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFTY, -32768) ||
       !SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHTX, -2345) ||
       !SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768))
    {
        return 2;
    }
    SDL_UpdateJoysticks();
    HostInput::NotifyDeviceChange();
    const auto inserted = HostInput::GetConnectionSnapshot(false, true);
    const auto added = inserted.currentMask & ~original;
    if(!std::has_single_bit(added) || !(added & inserted.changedMask))
    {
        return 3;
    }
    const auto port = static_cast<std::uint32_t>(std::countr_zero(added));
    HostInput::GamepadState state{};
    // Virtual joystick triggers rest at the minimum of the signed axis.
    if(!HostInput::Poll(port, state) || state.analogButtons[6] != 0 ||
       !SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 32767))
    {
        return 8;
    }
    SDL_UpdateJoysticks();
    if(!HostInput::Poll(port, state) || state.analogButtons[0] != 255 || state.buttons != 8 ||
       state.leftThumbY != 32767 || state.rightThumbX != -2345 || state.analogButtons[6] != 255)
    {
        std::fprintf(stderr, "A %u buttons %u leftY %d rightX %d trigger %u\n", state.analogButtons[0],
                     state.buttons, state.leftThumbY, state.rightThumbX, state.analogButtons[6]);
        return 4;
    }
    if(HostInput::SetRumble(port, 123, 456) != 0 || !rumble)
    {
        return 5;
    }
    SDL_CloseJoystick(joystick);
    if(!SDL_DetachVirtualJoystick(id))
    {
        return 6;
    }
    HostInput::NotifyDeviceChange();
    const auto removed = HostInput::GetConnectionSnapshot(false, true);
    return removed.currentMask == original && (added & removed.changedMask) && !HostInput::Poll(port, state) ? 0 : 7;
}
} // namespace

int main()
{
    if(!HostInput::Initialize())
    {
        return 1;
    }
    const auto result = CheckController();
    if(result)
    {
        std::fprintf(stderr, "SDL controller check %d failed (%s)\n", result, SDL_GetError());
    }
    HostInput::Shutdown();
    return result;
}
