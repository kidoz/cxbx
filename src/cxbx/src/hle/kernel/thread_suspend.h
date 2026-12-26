#pragma once

#include "thread_suspension.h"
#include <windows.h>

struct EmuThreadSuspendState : cxbx::kernel::ThreadSuspension
{
    explicit EmuThreadSuspendState(ULONG count, bool liveGuest = false)
        : ThreadSuspension(count), LiveGuest(liveGuest) {}

    LONG BaseIncrement = 0;
    // Looking up a host thread for suspension must not create a guest thread.
    bool LiveGuest = false;
};

// Lock across the guest count update and the corresponding host transition.
extern std::mutex g_EmuThreadSuspendCountsMutex;
EmuThreadSuspendState* EmuFindThreadStateLocked(DWORD id);
void EmuRegisterThreadStateLocked(DWORD id, ULONG count);
ULONG EmuTrackedThreadCountLocked();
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
