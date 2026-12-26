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
bool EmuSuspendThreadAtGuestBoundary(HANDLE ThreadHandle);
bool EmuResumeThreadState(
    HANDLE ThreadHandle, EmuThreadSuspendState& SuspendState);
