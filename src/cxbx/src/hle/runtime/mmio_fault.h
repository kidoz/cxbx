// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_MMIO_FAULT_H
#define CXBX_MMIO_FAULT_H

#include "core/x86_exception.h"
#include <windows.h>

inline constexpr ULONG EmuApuMmioBase = 0xFE800000;
inline constexpr ULONG EmuApuVpBase = 0x00020000;

enum class MemorySpace
{
    Physical,
    Mmio
};

bool EmulateRegisterMemoryFlags(cxbx::X86ThreadContext* context, const BYTE* instruction,
                                ULONG fault, MemorySpace space);
bool EmuTryEmulateMmioAccess(cxbx::X86Fault& fault);
ULONG EmuTakeMmioFaultCount();

#endif
