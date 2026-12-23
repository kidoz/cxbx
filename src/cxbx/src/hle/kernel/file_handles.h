#pragma once

#include "guest_file_path.h"
#include <windows.h>

// Borrowed drive handles and per-open buffering state for the kernel file APIs.
bool EmuIsUnbufferedFileHandle(HANDLE handle);
void EmuSetUnbufferedFileHandle(HANDLE handle, bool unbuffered);
bool EmuRootDirectoryIsAllowed(HANDLE root, bool& readOnly);
HANDLE EmuHandleForGuestRoot(cxbx::kernel::GuestFileRoot root);
bool EmuInitializePartitions(const char* dataRoot, DWORD titleVersion);
bool EmuResolveSystemDirectory(char* relative, std::size_t capacity);
