#pragma once

#include <windows.h>
#include <mutex>
#include <memory>

// Transfers ownership of the native synchronization object to the guest table.
NTSTATUS EmuPublishSyncHandle(HANDLE* handle);
std::shared_ptr<void> EmuPinSyncHandle(HANDLE handle);
bool EmuSignalGuestEvent(HANDLE handle);

// Serialize object references with guest handle publication, duplication
// and close. All functions below require this lock and host FS.
extern std::mutex g_EmuGuestHandlesMutex;

// A shared owner pins virtual handles. Legacy objects require a native duplicate.
HANDLE EmuWaitSourceLocked(HANDLE handle, std::shared_ptr<void>& owner);
void* EmuObjectForHandleLocked(HANDLE handle);
NTSTATUS EmuRetainHostHandleLocked(HANDLE source, HANDLE* retained);
NTSTATUS EmuOpenObjectHandleLocked(HANDLE source, HANDLE* target, void* object);
NTSTATUS EmuCloseHostHandleLocked(HANDLE handle);
void EmuAddObjectHandleLocked(void* object);
void EmuDropObjectHandleLocked(void* object);
