#pragma once

#include <windows.h>
#include <mutex>

// Serialize object references with guest handle publication, duplication
// and close. All functions below require this lock and host FS.
extern std::mutex g_EmuGuestHandlesMutex;

bool EmuIsPublishedGuestHandleLocked(HANDLE handle);
void* EmuObjectForHandleLocked(HANDLE handle);
NTSTATUS EmuRetainHostHandleLocked(HANDLE source, HANDLE* retained);
NTSTATUS EmuOpenObjectHandleLocked(HANDLE source, HANDLE* target, void* object);
NTSTATUS EmuCloseHostHandleLocked(HANDLE handle);
void EmuAddObjectHandleLocked(void* object);
void EmuDropObjectHandleLocked(void* object);
