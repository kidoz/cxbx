// SPDX-License-Identifier: MIT
#pragma once

#include "core/thread_boundary.h"

namespace cxbx::platform
{
// The separate 64-bit Windows host tools sample native workers, not guest
// registers. Keep their full instruction and stack pointers out of Xbox state.
#ifdef _WIN64
struct NativeContext
{
    std::uintptr_t Rip, Rsp, Rbp;
};
using ApcKey = std::uintptr_t;
#else
using NativeContext = X86ThreadContext;
using ApcKey = unsigned long;
#endif

// Borrowed handle. The guest handle table or the diagnostic capture owns it.
struct NativeThread
{
    void* handle;
    using Entry = unsigned long(__stdcall*)(void*);
    static bool QueueWork(Entry entry, void* parameter);
    static NativeThread CreateGuest(Entry entry, void* parameter, bool suspended,
                                    unsigned long& id, unsigned long& error);
    static NativeThread Current();
    static unsigned long CurrentId();
    static bool Alive(unsigned long id);
    static void PinGuestCpu();
    [[noreturn]] static void Exit(std::uint32_t status);

    unsigned long Id() const;
    bool IsCurrent() const;
    bool IsLocal() const;
    bool QueueApc(void(__stdcall* dispatch)(ApcKey), ApcKey key) const;
    bool SetPriority(int priority) const;
    bool ExitCode(unsigned long* code) const;
    bool Suspend(std::uint32_t* previous = nullptr) const;
    bool Resume() const;
    bool Context(NativeContext& context) const;
    std::uint32_t SuspendCount() const;
};

// Enumerate other threads in this emulator process without allocating a list.
class ThreadSnapshot
{
  public:
    ThreadSnapshot();
    ~ThreadSnapshot();
    ThreadSnapshot(const ThreadSnapshot&) = delete;
    ThreadSnapshot& operator=(const ThreadSnapshot&) = delete;
    explicit operator bool() const;
    unsigned long Next();

  private:
    void* snapshot;
    bool started{};
};

class ThreadCapture
{
  public:
    explicit ThreadCapture(unsigned long id);
    ~ThreadCapture();
    ThreadCapture(const ThreadCapture&) = delete;
    ThreadCapture& operator=(const ThreadCapture&) = delete;
    explicit operator bool() const { return thread.handle != nullptr; }
    bool Begin(NativeContext& context);
    bool Finish();
    const unsigned long id;

  private:
    NativeThread thread;
    // The suspension is shared with the diagnostic watchdog.
    // Its state is embedded so capture does not allocate while parked.
    cxbx::kernel::CaptureSuspension suspension;
};
} // namespace cxbx::platform
