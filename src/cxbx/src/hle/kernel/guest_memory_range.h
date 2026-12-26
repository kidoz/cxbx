#pragma once

#include <windows.h>

inline constexpr NTSTATUS EmuStatusAccessViolation = (NTSTATUS)0xC0000005;
inline constexpr NTSTATUS EmuStatusInsufficientResources = (NTSTATUS)0xC000009A;

bool EmuIsWritableMemoryRange(PVOID address, SIZE_T size);
bool EmuIsReadableMemoryRange(const void* address, SIZE_T size);
