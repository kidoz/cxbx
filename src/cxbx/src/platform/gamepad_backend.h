// SPDX-License-Identifier: MIT
#pragma once

#include "core/host_input.h"

namespace HostInput::backend
{
// Keep the controller status values returned through XInputSetState.
constexpr std::uint32_t Success = 0;
constexpr std::uint32_t BadArguments = 160;
constexpr std::uint32_t Disconnected = 1167;

// Calls are serialized by the host input lock.
bool Initialize();
void Discover(std::uint32_t keyboardPort);
bool AttachWindow(void* window);
std::uint32_t Poll(std::uint32_t port, XInputGamepad& state);
std::uint32_t Rumble(std::uint32_t port, std::uint16_t left, std::uint16_t right);
void Shutdown();
} // namespace HostInput::backend
