// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "kernel_lifecycle.h"

int main()
{
    const DWORD id = GetCurrentThreadId();
    EmuRegisterInitialThread();
    {
        const std::lock_guard lock(g_EmuThreadSuspendCountsMutex);
        auto* current = EmuFindThreadStateLocked(id);
        if(!current || EmuTrackedThreadCountLocked() != 1)
        {
            return 1;
        }
        current->BaseIncrement = 3;
    }
    EmuRetireCurrentThread();

    const std::lock_guard lock(g_EmuThreadSuspendCountsMutex);
    if(EmuFindThreadStateLocked(id) || EmuTrackedThreadCountLocked() != 0)
    {
        return 2;
    }
    // A lookup via a retained handle is not a new guest thread.
    auto& observed = EmuThreadSuspendStateForHandleLocked(GetCurrentThread());
    observed.BaseIncrement = 7;
    if(EmuTrackedThreadCountLocked() != 0)
    {
        return 3;
    }
    // Force ID reuse without depending on the Windows scheduler.
    EmuRegisterThreadStateLocked(id, 1);
    auto* reused = EmuFindThreadStateLocked(id);
    return reused && reused->BaseIncrement == 0 && reused->LogicalCount == 1 &&
                   reused->HostCount == 1 && EmuTrackedThreadCountLocked() == 1
               ? 0
               : 4;
}
