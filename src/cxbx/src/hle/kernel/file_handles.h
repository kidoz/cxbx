#pragma once

#include "guest_file_path.h"
#include <windows.h>
#include <memory>
#include <mutex>

// NtClose accepts guest object pointers above the physical map base.
// Keep the boundary and the invalid-handle sentinel distinct.
inline bool EmuIsGuestObjectHandle(HANDLE handle)
{
    const auto value = reinterpret_cast<ULONG_PTR>(handle);
    return value > 0x80000000u && handle != INVALID_HANDLE_VALUE;
}

// Aliases of an open directory share both its host position and the entry
// waiting for a large enough guest buffer. Serialize only that directory's reads.
struct EmuDirectoryCursor
{
    std::mutex mutex;
    std::unique_ptr<BYTE[]> pending;
};

std::shared_ptr<EmuDirectoryCursor> EmuDirectoryCursorForHandle(HANDLE handle);
namespace cxbx::kernel
{
class SyncTrace;
}
NTSTATUS EmuCloseHostHandle(HANDLE handle, cxbx::kernel::SyncTrace* trace = nullptr);
NTSTATUS EmuDuplicateHostHandle(HANDLE source, HANDLE* target, DWORD options, cxbx::kernel::SyncTrace* trace = nullptr);

// Borrowed drive handles and per-open buffering state for the kernel file APIs.
bool EmuIsUnbufferedFileHandle(HANDLE handle);
// Include only handles returned to the title. Borrowed host roots and
// internal handles do not contribute to PsQueryStatistics.
void EmuRecordGuestHandle(HANDLE handle, bool unbuffered = false);
ULONG EmuGuestHandleCount();
bool EmuRootDirectoryIsAllowed(HANDLE root, bool& readOnly);
HANDLE EmuHandleForGuestRoot(cxbx::kernel::GuestFileRoot root);
bool EmuMountUtilityDrive(bool format);
bool EmuMountSecondaryUtilityDrive();
bool EmuSwapUtilityDrives();
bool EmuResolveSystemDirectory(char* relative, std::size_t capacity);
