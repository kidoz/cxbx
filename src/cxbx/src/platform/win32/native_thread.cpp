// SPDX-License-Identifier: MIT
#include "win32/native_thread.h"
#include "win32/x86_context.h"

#include <windows.h>
#include <tlhelp32.h>

namespace cxbx::platform
{
namespace
{
// A snapshot can outlive a thread ID. Check ownership on the opened handle.
HANDLE OpenPeer(DWORD id, DWORD access)
{
    if(!id || id == GetCurrentThreadId())
    {
        return nullptr;
    }
    HANDLE thread = OpenThread(access | THREAD_QUERY_LIMITED_INFORMATION, FALSE, id);
    if(thread && GetProcessIdOfThread(thread) != GetCurrentProcessId())
    {
        CloseHandle(thread);
        return nullptr;
    }
    return thread;
}
} // namespace

NativeThread NativeThread::CreateGuest(Entry entry, void* parameter, bool suspended,
                                       unsigned long& id, unsigned long& error)
{
    // Guest stack requests exclude host wrapper, CRT and APC frames. The FS
    // adapter commits this reservation before entering guest code.
    constexpr SIZE_T stack = 2 * 1024 * 1024;
    DWORD tid{};
    const auto flags = STACK_SIZE_PARAM_IS_A_RESERVATION | (suspended ? CREATE_SUSPENDED : 0);
    HANDLE result = CreateThread(nullptr, stack, entry, parameter, flags, &tid);
    error = result ? 0 : GetLastError();
    id = result ? tid : 0;
    return { result };
}

bool NativeThread::QueueWork(Entry entry, void* parameter)
{
    return QueueUserWorkItem(entry, parameter, WT_EXECUTEDEFAULT) != 0;
}

NativeThread NativeThread::Current()
{
    return { GetCurrentThread() };
}

unsigned long NativeThread::CurrentId()
{
    return GetCurrentThreadId();
}

unsigned long NativeThread::Id() const
{
    return handle && handle != INVALID_HANDLE_VALUE ? GetThreadId(handle) : 0;
}

bool NativeThread::IsCurrent() const
{
    return Id() == CurrentId();
}

bool NativeThread::IsLocal() const
{
    return GetProcessIdOfThread(handle) == GetCurrentProcessId();
}

bool NativeThread::QueueApc(void(__stdcall* dispatch)(ApcKey), ApcKey key) const
{
    return QueueUserAPC(dispatch, handle, key) != 0;
}

bool NativeThread::Alive(unsigned long id)
{
    if(id == CurrentId())
    {
        return true;
    }
    auto peer = OpenPeer(id, SYNCHRONIZE);
    if(!peer)
    {
        return false;
    }
    const bool running = WaitForSingleObject(peer, 0) == WAIT_TIMEOUT;
    CloseHandle(peer);
    return running;
}

void NativeThread::PinGuestCpu()
{
    // Only guest workers share the CPU first assigned to a guest thread.
    static const DWORD_PTR mask = []() -> DWORD_PTR
    {
        DWORD_PTR available{}, system{};
        if(!GetProcessAffinityMask(GetCurrentProcess(), &available, &system) || !available)
        {
            return 0;
        }
        const auto cpu = GetCurrentProcessorNumber();
        const auto selected = cpu < sizeof(DWORD_PTR) * 8 ? DWORD_PTR{ 1 } << cpu : 0;
        return (selected & available) ? selected : available & (0u - available);
    }();
    if(mask)
    {
        SetThreadAffinityMask(GetCurrentThread(), mask);
    }
}

void NativeThread::Exit(std::uint32_t status)
{
    ExitThread(status);
}

bool NativeThread::SetPriority(int priority) const
{
    return SetThreadPriority(handle, priority) != FALSE;
}

bool NativeThread::ExitCode(unsigned long* code) const
{
    return GetExitCodeThread(handle, code) != FALSE;
}

bool NativeThread::Suspend(std::uint32_t* previous) const
{
    const auto count = SuspendThread(handle);
    if(count == static_cast<DWORD>(-1))
    {
        return false;
    }
    if(previous)
    {
        *previous = count;
    }
    return true;
}

bool NativeThread::Resume() const
{
    return ResumeThread(handle) != static_cast<DWORD>(-1);
}

bool NativeThread::Context(NativeContext& context) const
{
    CONTEXT native{};
    native.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if(!GetThreadContext(handle, &native))
    {
        return false;
    }
#ifdef _WIN64
    context = { native.Rip, native.Rsp, native.Rbp };
#else
    context = ReadRegisters(native);
#endif
    return true;
}

std::uint32_t NativeThread::SuspendCount() const
{
    std::uint32_t count{};
    return !IsCurrent() && Suspend(&count) && Resume() ? count : 0;
}

ThreadSnapshot::ThreadSnapshot() : snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0))
{
}

ThreadSnapshot::~ThreadSnapshot()
{
    if(*this)
    {
        CloseHandle(snapshot);
    }
}

ThreadSnapshot::operator bool() const
{
    return snapshot != INVALID_HANDLE_VALUE;
}

unsigned long ThreadSnapshot::Next()
{
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    while(started ? Thread32Next(snapshot, &entry) : Thread32First(snapshot, &entry))
    {
        started = true;
        if(entry.th32OwnerProcessID == GetCurrentProcessId() && entry.th32ThreadID != GetCurrentThreadId())
        {
            return entry.th32ThreadID;
        }
        entry.dwSize = sizeof(entry);
    }
    return 0;
}

ThreadCapture::ThreadCapture(unsigned long tid)
    : id(tid), thread{ OpenPeer(tid, THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT) }
{
}

ThreadCapture::~ThreadCapture()
{
    if(thread.handle)
    {
        Finish();
        CloseHandle(thread.handle);
    }
}

bool ThreadCapture::Begin(NativeContext& context)
{
    return thread.handle && suspension.Begin(thread) && thread.Context(context);
}

bool ThreadCapture::Finish()
{
    return suspension.Finish(thread);
}
} // namespace cxbx::platform
