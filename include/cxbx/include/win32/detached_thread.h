// SPDX-License-Identifier: MIT
#pragma once

#include <windows.h>

namespace cxbx::platform
{
// Only for workers whose lifetime is independent of the caller. Leave
// GetLastError intact on creation failure so the caller can report it.
[[nodiscard]] inline bool StartDetachedThread(LPTHREAD_START_ROUTINE routine, void* context = nullptr)
{
    HANDLE worker = CreateThread(nullptr, 0, routine, context, 0, nullptr);
    if(!worker)
        return false;
    CloseHandle(worker);
    return true;
}
} // namespace cxbx::platform
