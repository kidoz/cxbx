#pragma once

#include <cstdint>

void EmuUsb0Reset();

// Runtime access to the primary OHCI controller, including its frame clock.
bool EmuUsb0IsMmioAddress(std::uint32_t address);
std::uint32_t EmuUsb0ReadRegister32(std::uint32_t address);
void EmuUsb0WriteRegister32(std::uint32_t address, std::uint32_t value);
void EmuUsb0SignalInterrupt(void (*service)());
