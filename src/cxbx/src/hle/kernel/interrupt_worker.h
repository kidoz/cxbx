// SPDX-License-Identifier: MIT
#pragma once

#include "core/detached_thread.h"
#include "emulation_runtime.h"
#include "fs_emulation.h"

#include <cstdio>
#include <mutex>

namespace cxbx::kernel
{
// Interrupt sources live for the guest process. Only publish a successful
// launch so a later device connection can retry a failed start.
class InterruptWorker
{
  public:
    template <class Routine>
    void Start(const char* name, Routine run)
    {
        const std::lock_guard lock(mutex);
        if(started)
        {
            return;
        }
        const auto entry = [run](void*)
        {
            EmuGenerateFS(g_pTLS, g_pTLSData);
            run();
            EmuCleanupFS();
        };
        started = platform::StartDetachedThread(entry);
        if(!started)
        {
            EmuWarning("Could not start %s thread", name);
            return;
        }
        std::printf("EmuKrnl: started %s thread.\n", name);
        std::fflush(stdout);
    }

  private:
    std::mutex mutex;
    bool started{};
};
} // namespace cxbx::kernel
