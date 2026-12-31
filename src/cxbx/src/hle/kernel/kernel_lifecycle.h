#pragma once

#include <windows.h>

// Called on host FS before the guest starts. Returns a diagnostic on failure.
[[nodiscard]] const char* EmuInitializeGuestDrives(const char* xbeDirectory, const char* dataRoot, DWORD titleId, DWORD version,
                                                   bool mountUtility = true, bool formatUtility = false);

void EmuInitializeSystemMemory();
void EmuRegisterInitialThread();
void EmuRetireCurrentThread();
// Called from host FS on both normal worker return and explicit termination.
[[noreturn]] void EmuFinishGuestThread(DWORD status);
