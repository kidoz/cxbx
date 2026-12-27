// SPDX-License-Identifier: MIT
#define _XBOXKRNL_LOCAL_
#define POINTER_64 __ptr64
#include <windows.h>
namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "win32/native_sync.h"

namespace cxbx::platform
{
NativeSync NativeSync::Event(bool manual, bool signaled)
{
    return { CreateEventW(nullptr, manual, signaled, nullptr) };
}

NativeSync NativeSync::Semaphore(long initial, long maximum)
{
    return { CreateSemaphoreW(nullptr, initial, maximum, nullptr) };
}

NativeSync NativeSync::Mutant(bool owned)
{
    return { CreateMutexW(nullptr, owned, nullptr) };
}

long NativeSync::Set(long* previous) const
{
    return NtDll::NtSetEvent(handle, previous);
}

long NativeSync::Clear() const
{
    return NtDll::NtClearEvent(handle);
}

long NativeSync::Pulse(long* previous) const
{
    if(previous)
    {
        *previous = 0;
    }
    return PulseEvent(handle) ? 0 : static_cast<long>(0xc0000008u);
}

long NativeSync::ReleaseMutant(long* previous) const
{
    if(!NtDll::NtReleaseMutant)
    {
        return static_cast<long>(0xc0000002u);
    }
    return NtDll::NtReleaseMutant(handle, previous);
}

long NativeSync::ReleaseSemaphore(long count, long* previous) const
{
    if(!NtDll::NtReleaseSemaphore)
    {
        return static_cast<long>(0xc0000002u);
    }
    return NtDll::NtReleaseSemaphore(handle, count, previous);
}

long NativeSync::Wait(bool alertable, void* timeout) const
{
    return NtDll::NtWaitForSingleObject(handle, alertable, static_cast<NtDll::PLARGE_INTEGER>(timeout));
}

long NativeSync::SignalAndWait(void* target, bool alertable, void* timeout) const
{
    return NtDll::NtSignalAndWaitForSingleObject(handle, target, alertable, static_cast<NtDll::PLARGE_INTEGER>(timeout));
}

long NativeSync::WaitMultiple(void** handles, std::uint32_t count, bool all, bool alertable, void* timeout)
{
    return NtDll::NtWaitForMultipleObjects(count, handles, all ? 0 : 1, alertable, static_cast<NtDll::PLARGE_INTEGER>(timeout));
}

long NativeSync::Delay(bool alertable, void* interval)
{
    return NtDll::NtDelayExecution(alertable, static_cast<NtDll::PLARGE_INTEGER>(interval));
}

long NativeSync::Duplicate(void** target, std::uint32_t options) const
{
    return NtDll::NtDuplicateObject(GetCurrentProcess(), handle, GetCurrentProcess(), target, 0, 0, options | DUPLICATE_SAME_ACCESS);
}

long NativeSync::Close() const
{
    return NtDll::NtClose(handle);
}
} // namespace cxbx::platform
