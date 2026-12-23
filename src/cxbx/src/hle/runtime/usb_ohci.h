#pragma once

// Runtime access to the primary OHCI controller, including its frame clock.
bool EmuUsb0IsMmioAddress(unsigned long address);
unsigned long EmuUsb0ReadRegister32(unsigned long address);
void EmuUsb0WriteRegister32(unsigned long address, unsigned long value);
extern "C" bool EmuUsb0InterruptPending();
extern "C" void EmuUsb0SignalInterrupt();
