// SPDX-License-Identifier: MIT
#include "platform/gamepad_backend.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>

namespace HostInput::backend
{
namespace
{
std::array<SDL_Gamepad*, MaxPorts> pads{};
bool initialized = false;

std::int16_t InvertY(std::int16_t axis)
{
    return static_cast<std::int16_t>(std::min(-axis, 32767));
}

std::uint8_t Trigger(std::int16_t axis)
{
    return static_cast<std::uint8_t>(std::max(0, int(axis)) * 255 / 32767);
}
} // namespace

bool Initialize()
{
    initialized = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    return initialized;
}

bool AttachWindow(void*)
{
    return true;
}

void Discover(std::uint32_t keyboardPort)
{
    // Keep devices on their assigned Xbox ports when an earlier pad leaves.
    SDL_UpdateGamepads();
    for(auto& pad : pads)
    {
        if(pad && !SDL_GamepadConnected(pad))
        {
            SDL_CloseGamepad(pad);
            pad = nullptr;
        }
    }
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for(int i = 0; ids && i < count; ++i)
    {
        auto freePort = std::find(pads.begin(), pads.end(), nullptr);
        if(freePort != pads.end() && freePort - pads.begin() == keyboardPort)
        {
            freePort = std::find(freePort + 1, pads.end(), nullptr);
        }
        if(freePort == pads.end())
        {
            break;
        }
        if(std::none_of(pads.begin(), pads.end(), [&](auto* pad)
                        { return pad && SDL_GetGamepadID(pad) == ids[i]; }))
        {
            *freePort = SDL_OpenGamepad(ids[i]);
        }
    }
    SDL_free(ids);
}

std::uint32_t Poll(std::uint32_t port, XInputGamepad& state)
{
    auto* pad = pads[port];
    if(!pad)
    {
        return Disconnected;
    }
    SDL_UpdateGamepads();
    if(!SDL_GamepadConnected(pad))
    {
        SDL_CloseGamepad(pad);
        pads[port] = nullptr;
        return Disconnected;
    }
    state = {};
    auto button = [&](SDL_GamepadButton key, XInputButton value)
    {
        if(SDL_GetGamepadButton(pad, key))
        {
            state.buttons |= static_cast<std::uint16_t>(value);
        }
    };
    button(SDL_GAMEPAD_BUTTON_SOUTH, XInputButton::A);
    button(SDL_GAMEPAD_BUTTON_EAST, XInputButton::B);
    button(SDL_GAMEPAD_BUTTON_WEST, XInputButton::X);
    button(SDL_GAMEPAD_BUTTON_NORTH, XInputButton::Y);
    button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, XInputButton::LeftShoulder);
    button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, XInputButton::RightShoulder);
    button(SDL_GAMEPAD_BUTTON_LEFT_STICK, XInputButton::LeftThumb);
    button(SDL_GAMEPAD_BUTTON_RIGHT_STICK, XInputButton::RightThumb);
    button(SDL_GAMEPAD_BUTTON_START, XInputButton::Start);
    button(SDL_GAMEPAD_BUTTON_BACK, XInputButton::Back);
    button(SDL_GAMEPAD_BUTTON_DPAD_UP, XInputButton::DPadUp);
    button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, XInputButton::DPadDown);
    button(SDL_GAMEPAD_BUTTON_DPAD_LEFT, XInputButton::DPadLeft);
    button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, XInputButton::DPadRight);
    state.leftThumbX = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    state.leftThumbY = InvertY(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY));
    state.rightThumbX = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
    state.rightThumbY = InvertY(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY));
    state.leftTrigger = Trigger(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    state.rightTrigger = Trigger(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    return Success;
}

std::uint32_t Rumble(std::uint32_t port, std::uint16_t left, std::uint16_t right)
{
    auto* pad = pads[port];
    if(!pad || !SDL_GamepadConnected(pad))
    {
        return Disconnected;
    }
    constexpr std::uint32_t unsupported = 50;
    return SDL_RumbleGamepad(pad, left, right, SDL_MAX_UINT32) || (!left && !right) ? Success : unsupported;
}

void Shutdown()
{
    for(auto& pad : pads)
    {
        if(pad)
        {
            SDL_CloseGamepad(pad);
            pad = nullptr;
        }
    }
    if(initialized)
    {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
        initialized = false;
    }
}
} // namespace HostInput::backend
