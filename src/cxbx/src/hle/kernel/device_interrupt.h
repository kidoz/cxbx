#pragma once

#include "display_interrupt.h"

inline constexpr ULONG EmuUsbInterruptLevel = 1;
inline constexpr ULONG EmuNvnetInterruptLevel = 4;
EmuKInterrupt* EmuDeviceInterrupt(ULONG level);
void EmuStartDeviceInterrupt(ULONG level);
