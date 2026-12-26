// SPDX-License-Identifier: MIT
#include "win32/detached_thread.h"

namespace
{
DWORD WINAPI Signal(void* event)
{
    SetEvent(event);
    return 0;
}
} // namespace

int main()
{
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if(!event)
        return 1;
    auto run = [event]
    {
        return cxbx::platform::StartDetachedThread(Signal, event) &&
               WaitForSingleObject(event, 5000) == WAIT_OBJECT_0;
    };
    // Warm up the runtime before counting handles, including under ASan.
    DWORD before = 0, after = 0;
    if(!run() || !GetProcessHandleCount(GetCurrentProcess(), &before))
        return 2;
    for(int i = 0; i < 64; ++i)
        if(!run())
            return 3;
    if(!GetProcessHandleCount(GetCurrentProcess(), &after))
        return 4;
    CloseHandle(event);
    return after <= before ? 0 : 5;
}
