// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>
#include <cstdio>

// The native adapter resolves pinned guest buffers. The translated CPU
// accesses its own address space and never exposes a host pointer.
std::uint32_t EmuUsb0HostFromPhysical(std::uint32_t physical);
bool EmuUsb0ReadGuest(std::uint32_t physical, void* dest, std::uint32_t bytes);
bool EmuUsb0WriteGuest(std::uint32_t physical, const void* source, std::uint32_t bytes);
std::uint32_t UsbThreadId();
std::FILE* UsbTraceStream();
