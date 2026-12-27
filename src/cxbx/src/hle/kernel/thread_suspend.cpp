#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "thread_suspend.h"
#include "win32/native_thread.h"
#include "host_pages.h"
#include <cstdio>
#include <cstdlib>

bool EmuSuspendThreadAtGuestBoundary(HANDLE ThreadHandle)
{
    // Some titles use self-suspension for scheduling. Keep the existing
    // opt-in logical-only mode while investigating their scheduling.
    static const bool logicalOnly = []
    {
        const auto* value = std::getenv("CXBX_SUSPEND_LOGICAL");
        return value && value[0] == '1';
    }();
    if(logicalOnly)
    {
        return false;
    }

    const cxbx::platform::NativeThread thread{ ThreadHandle };
    const auto id = thread.Id();
    if(!id || !thread.IsLocal())
    {
        return false;
    }
    const auto allowed = [id](std::uint32_t ip)
    {
        const auto region = cxbx::kernel::host::QueryRegion(ip);
        const auto base = g_pXbeHeader ? g_pXbeHeader->dwBaseAddr : 0;
        const auto size = g_pXbeHeader ? g_pXbeHeader->dwSizeofImage : 0;
        // A critical region defers kernel APCs, including suspension.
        return cxbx::kernel::GuestExecutionAddress(ip, base, size, region.executable, region.imageMapping) &&
               EmuGetThreadKernelApcDisable(id) == 0;
    };
    std::uint32_t LastEip{};
    if(cxbx::kernel::SuspendAtBoundary(thread, allowed, LastEip))
    {
        return true;
    }

    // Name where the target was parked instead. A thread that is never caught
    // at a guest boundary is sitting in host code -- usually a wait entered on
    // the guest's behalf -- and the caller then records a logical-only
    // suspension that the guest cannot observe as taking effect.
    if(EmuSuspendTraceEnabled())
    {
        const auto region = cxbx::kernel::host::QueryRegion(LastEip);
        char ModulePath[MAX_PATH] = "<guest/anonymous>";
        if(region.allocationBase)
        {
            GetModuleFileNameA(reinterpret_cast<HMODULE>(region.allocationBase),
                               ModulePath, sizeof(ModulePath));
        }

        printf("SUSP| no-boundary target=0x%.04lX eip=0x%.08lX in=%s\n",
               id, static_cast<ULONG>(LastEip), ModulePath);
        fflush(stdout);
    }

    return false;
}

bool EmuResumeThreadState(
    HANDLE ThreadHandle, EmuThreadSuspendState& SuspendState)
{
    return SuspendState.Resume([ThreadHandle]
                               { return cxbx::platform::NativeThread{ ThreadHandle }.Resume(); });
}
