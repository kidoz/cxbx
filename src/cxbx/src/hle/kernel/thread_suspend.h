#pragma once

#include "guest_thread_registry.h"
#include <windows.h>

using EmuThreadSuspendState = cxbx::kernel::GuestThreadState;
extern cxbx::kernel::GuestThreadRegistry g_EmuThreads;

bool EmuSuspendTraceEnabled();
bool EmuIsValidHostThread(HANDLE ThreadHandle);
void EmuTraceSuspendLocked(
    const char* Operation, DWORD TargetThreadId,
    const EmuThreadSuspendState& SuspendState);
EmuThreadSuspendState&
EmuThreadSuspendStateForHandleLocked(HANDLE ThreadHandle);
void EmuSuspendOtherThread(HANDLE thread, EmuThreadSuspendState& state);
NTSTATUS EmuWaitForThreadObject(HANDLE object, bool alertable, void* timeout);
// Host FS only. Call after dropping wait pins and dispatcher locks.
void EmuWaitForGuestResume();
void EmuYieldGuestTurn();
bool EmuResumeThreadState(
    HANDLE ThreadHandle, EmuThreadSuspendState& SuspendState);
