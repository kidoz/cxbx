// SPDX-License-Identifier: MIT
#include "win32/native_timer.h"

#define POINTER_64 __ptr64
#include <windows.h>

namespace cxbx::platform
{
NativeTimer NativeTimer::Create(bool manualReset)
{
    return { CreateWaitableTimerW(nullptr, manualReset, nullptr) };
}

bool NativeTimer::Cancel() const
{
    return CancelWaitableTimer(handle) != FALSE;
}

bool NativeTimer::Set(std::int64_t due, std::int32_t period, void* routine, void* context) const
{
    LARGE_INTEGER time{};
    time.QuadPart = due;
    return SetWaitableTimer(handle, &time, period, reinterpret_cast<PTIMERAPCROUTINE>(routine),
                            context, FALSE) != FALSE;
}
} // namespace cxbx::platform
