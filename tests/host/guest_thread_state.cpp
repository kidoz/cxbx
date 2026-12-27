// SPDX-License-Identifier: MIT
#include "thread_suspend.h"
#include "kernel_lifecycle.h"

#include "win32/native_thread.h"
#include <atomic>

namespace
{
unsigned long __stdcall RunGuest(void* argument)
{
    static_cast<std::atomic<bool>*>(argument)->store(true);
    cxbx::platform::NativeThread::Exit(37);
}

bool TestNativeThread()
{
    using namespace cxbx::platform;
    std::atomic<bool> entered{};
    unsigned long id{}, error{};
    const auto worker = NativeThread::CreateGuest(RunGuest, &entered, true, id, error);
    if(!worker.handle)
    {
        return false;
    }
    bool valid = !error && id == worker.Id() && worker.IsLocal() && !worker.IsCurrent() &&
                 worker.SuspendCount() == 1 && NativeThread::Alive(id);
    ThreadSnapshot peers;
    bool listed = false;
    if(peers)
    {
        while(const auto peer = peers.Next())
        {
            if(peer == NativeThread::CurrentId())
            {
                valid = false;
            }
            listed |= peer == id;
        }
    }
    {
        ThreadCapture self(NativeThread::CurrentId());
        ThreadCapture capture(id);
        NativeContext context{};
        valid = valid && listed && !self && capture && capture.Begin(context);
#ifdef _WIN64
        valid = valid && context.Rip && context.Rsp;
#else
        valid = valid && context.Eip && context.Esp;
#endif
        valid = valid && capture.Finish() && !capture.Finish();
    }
    // A diagnostic capture must preserve the initial guest suspension.
    valid = valid && !entered && worker.SuspendCount() == 1;
    unsigned long code{};
    const bool finished = worker.Resume() && WaitForSingleObject(worker.handle, 5000) == WAIT_OBJECT_0 &&
                          worker.ExitCode(&code) && code == 37 && entered;
    CloseHandle(worker.handle);
    return valid && finished;
}
} // namespace

int main()
{
    if(!TestNativeThread())
    {
        return 5;
    }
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
