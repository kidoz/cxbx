#pragma once

#include <windows.h>
#include <mutex>

struct EmuThreadSuspendState
{
    ULONG LogicalCount = 0;
    ULONG HostCount = 0;
    bool SelfSuspendPending = false;
    LONG BaseIncrement = 0;
    // Looking up a host thread for suspension must not create a guest thread.
    bool LiveGuest = false;
};

// Lock across the guest count update and the corresponding host transition.
extern std::mutex g_EmuThreadSuspendCountsMutex;
EmuThreadSuspendState* EmuFindThreadStateLocked(DWORD id);
void EmuRegisterThreadStateLocked(DWORD id, ULONG count);
ULONG EmuTrackedThreadCountLocked();
void EmuRegisterInitialThread();
void EmuRetireCurrentThread();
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
bool EmuSuspendCurrentThread(
    HANDLE ThreadHandle, std::unique_lock<std::mutex>& Lock,
    EmuThreadSuspendState& SuspendState);
