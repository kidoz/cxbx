#pragma once

#include <windows.h>

// All entry points below run with host FS.
void EmuDiscardThreadApcs();
bool EmuCanDeliverIoApc();
bool EmuQueueGuestApc(HANDLE thread, PVOID routine, PVOID first, PVOID second, PVOID third);
void EmuQueueIoCompletion(PVOID routine, PVOID context, PVOID statusBlock);
