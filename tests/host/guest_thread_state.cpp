// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "kernel_lifecycle.h"

int main()
{
    const DWORD id = GetCurrentThreadId();
    EmuRegisterInitialThread();
    {
        const std::lock_guard lock(g_EmuThreads.mutex);
        auto* current = g_EmuThreads.FindLocked(id);
        if(!current || g_EmuThreads.LiveCountLocked() != 1)
        {
            return 1;
        }
        current->BaseIncrement = 3;
    }
    EmuRetireCurrentThread();

    const std::lock_guard lock(g_EmuThreads.mutex);
    if(g_EmuThreads.FindLocked(id) || g_EmuThreads.LiveCountLocked() != 0)
    {
        return 2;
    }
    // A lookup via a retained handle is not a new guest thread.
    auto& observed = EmuThreadSuspendStateForHandleLocked(GetCurrentThread());
    observed.BaseIncrement = 7;
    if(g_EmuThreads.LiveCountLocked() != 0)
    {
        return 3;
    }
    // Force ID reuse without depending on the Windows scheduler.
    g_EmuThreads.RegisterLocked(id, 1);
    auto* reused = g_EmuThreads.FindLocked(id);
    return reused && reused->BaseIncrement == 0 && reused->LogicalCount == 1 &&
                   reused->HostCount == 1 && g_EmuThreads.LiveCountLocked() == 1
               ? 0
               : 4;
}
