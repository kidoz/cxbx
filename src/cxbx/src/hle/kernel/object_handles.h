#pragma once

#include "guest_sync.h"
#include "sync_trace.h"
#include <windows.h>
#include <mutex>
#include <memory>

NTSTATUS EmuCreateSyncHandle(HANDLE* handle, cxbx::kernel::SyncKind kind, std::string_view name, ULONG flags, LONG initial, LONG typeOrLimit, cxbx::kernel::SyncTrace* trace = nullptr);
std::shared_ptr<void> EmuPinSyncHandle(HANDLE handle, cxbx::kernel::SyncKind kind = cxbx::kernel::SyncKind::Event, std::uint32_t* resourceId = nullptr);
bool EmuSignalGuestEvent(HANDLE handle, std::uint32_t* resourceId = nullptr);

// Serialize object references with guest handle publication, duplication
// and close. All functions below require this lock and host FS.
extern std::mutex g_EmuGuestHandlesMutex;

// All aliases share a body while the object manager holds a private source.
// The identity remains valid until that source closes under the same lock.
struct EmuSyncIdentity
{
    cxbx::kernel::SyncKind kind{};
    void* body = nullptr;
};

EmuSyncIdentity* EmuRetainedSyncLocked(HANDLE source);
NTSTATUS EmuRetainNamedSyncLocked(std::string_view name, ULONG flags, HANDLE* retained);

// A shared owner pins virtual handles. Legacy objects require a native duplicate.
HANDLE EmuWaitSourceLocked(HANDLE handle, std::shared_ptr<void>& owner, std::uint32_t& resourceId);
void* EmuObjectForHandleLocked(HANDLE handle);
NTSTATUS EmuRetainHostHandleLocked(HANDLE source, HANDLE* retained);
NTSTATUS EmuOpenObjectHandleLocked(HANDLE source, HANDLE* target, void* object);
NTSTATUS EmuCloseHostHandleLocked(HANDLE handle);
void EmuAddObjectHandleLocked(void* object);
void EmuDropObjectHandleLocked(void* object);
