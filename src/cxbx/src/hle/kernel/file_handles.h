#pragma once

#include "guest_file_path.h"
#include <windows.h>

// NtClose accepts guest object pointers above the physical map base.
// Keep the boundary and the invalid-handle sentinel distinct.
inline bool EmuIsGuestObjectHandle(HANDLE handle)
{
    const auto value = reinterpret_cast<ULONG_PTR>(handle);
    return value > 0x80000000u && handle != INVALID_HANDLE_VALUE;
}

// Borrowed drive handles and per-open buffering state for the kernel file APIs.
bool EmuIsUnbufferedFileHandle(HANDLE handle);
void EmuSetUnbufferedFileHandle(HANDLE handle, bool unbuffered);
bool EmuRootDirectoryIsAllowed(HANDLE root, bool& readOnly);
HANDLE EmuHandleForGuestRoot(cxbx::kernel::GuestFileRoot root);
bool EmuInitializePartitions(const char* dataRoot, DWORD titleVersion);
bool EmuResolveSystemDirectory(char* relative, std::size_t capacity);
