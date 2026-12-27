// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::platform
{
// The NT wait API supports files, timers and thread handles in the same
// transaction as synchronization objects and delivers alertable APCs.
struct NativeSync
{
    void* handle;
    static NativeSync Event(bool manual, bool signaled);
    static NativeSync Semaphore(long initial, long maximum);
    static NativeSync Mutant(bool owned);
    long Set(long* previous = nullptr) const;
    long Clear() const;
    long Pulse(long* previous) const;
    long ReleaseMutant(long* previous) const;
    long ReleaseSemaphore(long count, long* previous) const;
    long Wait(bool alertable, void* timeout) const;
    long SignalAndWait(void* target, bool alertable, void* timeout) const;
    static long WaitMultiple(void** handles, std::uint32_t count, bool all, bool alertable, void* timeout);
    static long Delay(bool alertable, void* interval);
    long Duplicate(void** target, std::uint32_t options = 0) const;
    long Close() const;
};
} // namespace cxbx::platform
