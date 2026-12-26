#pragma once

#include <windows.h>
#include "contiguous_alias.h"

inline constexpr ULONG EmuPhysicalMapBase = cxbx::runtime::alias::MapBase;
inline constexpr ULONG EmuPhysicalMapEnd = 0x8FFFFFFF;
inline constexpr ULONG EmuPhysicalRamMirrorSize = 0x04000000;
inline constexpr ULONG EmuPhysicalRamMirrorMask = EmuPhysicalRamMirrorSize - 1;
inline constexpr ULONG EmuPhysicalShadowBase = 0xF0000000;
inline constexpr ULONG EmuPhysicalShadowEnd = 0xFCFFFFFF;

bool EmuIsPhysicalMapAddress(ULONG Address);
bool EmuIsWritableHostRange(ULONG Address, ULONG Size);
BYTE* EmuPhysicalHostSpan(ULONG Address, ULONG Size);
bool EmuReadPhysicalMap(ULONG Address, ULONG Size, ULONG* Value);
bool EmuWritePhysicalMap(ULONG Address, ULONG Size, ULONG Value);
bool EmuNv2aPhysicalPushSpanMapped(ULONG Address, ULONG Size);
bool EmuWritePhysicalMapBytes(ULONG Address, const BYTE* Data, ULONG Size);
bool EmuWritePhysicalMapRepeated(ULONG Address, ULONG Count, ULONG Size, ULONG Value, bool DirectionDown);
bool EmuCopyToPhysicalMapRepeated(ULONG DestinationAddress, ULONG SourceAddress, ULONG Count, ULONG Size, bool DirectionDown);
bool EmuCopyPhysicalMapBlock(ULONG Address, BYTE* Dst, ULONG Size);
