#pragma once

#include <windows.h>

bool EmuLookupMmioRegister(ULONG Address, ULONG* Value);
void EmuStoreMmioRegister(ULONG Address, ULONG Value);
bool EmuIsMmioAddress(ULONG Address);
bool EmuMmioTraceEnabled();
bool EmuIsStubMmioAddress(ULONG Address);
ULONG EmuReadMmio(ULONG Address, ULONG Size);
void EmuWriteMmio(ULONG Address, ULONG Size, ULONG Value);

// Device handlers consume aligned words except for native ACI byte writes.
bool EmuNv2aIsMmioAddress(ULONG Address);
bool EmuApuIsMmioAddress(ULONG Address);
bool EmuAciIsMmioAddress(ULONG Address);
bool EmuNvnetIsMmioAddress(ULONG Address);
ULONG EmuApuReadRegister32(ULONG Address);
ULONG EmuAciReadRegister32(ULONG Address);
ULONG EmuNvnetReadRegister32(ULONG Address);
ULONG EmuNv2aReadRegister32(ULONG Address);
void EmuApuWriteRegister32(ULONG Address, ULONG Value);
void EmuAciWriteRegister(ULONG Address, ULONG Size, ULONG Value);
void EmuNvnetWriteRegister32(ULONG Address, ULONG Value);
void EmuNv2aWriteRegister32(ULONG Address, ULONG Value);
