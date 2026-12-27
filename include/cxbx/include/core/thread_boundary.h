// SPDX-License-Identifier: MIT
#pragma once

#include "core/x86_thread_context.h"
#include <atomic>
#include <thread>

namespace cxbx::kernel
{
// The converted XBE is a module too. Guest code may also run in anonymous
// executable memory. Never suspend inside the host runtime or a critical region.
constexpr bool GuestExecutionAddress(std::uint32_t ip, std::uint32_t base, std::uint32_t size,
                                     bool executable, bool imageMapping)
{
    return ip >= 0x10000 && ip < 0x80000000 && executable &&
           (!imageMapping || (ip >= base && ip - base < size));
}

template <class Thread, class Allowed>
bool SuspendAtBoundary(Thread& thread, Allowed allowed, std::uint32_t& lastIp)
{
    if(thread.IsCurrent())
    {
        return false;
    }
    for(unsigned attempt = 0; attempt < 64; ++attempt)
    {
        if(!thread.Suspend())
        {
            return false;
        }
        X86ThreadContext context{};
        if(thread.Context(context) && allowed(context.Eip))
        {
            return true;
        }
        lastIp = context.Eip;
        if(!thread.Resume())
        {
            return false;
        }
        std::this_thread::yield();
    }
    return false;
}

// A sampler and its watchdog can finish the same capture. Only the owner
// of a successful suspension may resume it. Cancellation while Suspend is
// in flight must not consume a suspension belonging to the guest.
class CaptureSuspension
{
  public:
    template <class Thread>
    bool Begin(Thread& thread)
    {
        if(state.load() != State::Starting)
        {
            return false;
        }
        if(!thread.Suspend())
        {
            state.store(State::Finished);
            return false;
        }
        auto expected = State::Starting;
        if(!state.compare_exchange_strong(expected, State::Held))
        {
            // A cancellation arrived during the host call. A failed
            // resume may be retried by the capture owner on teardown.
            if(!thread.Resume())
            {
                state.store(State::Held);
            }
            return false;
        }
        return true;
    }

    template <class Thread>
    bool Finish(Thread& thread)
    {
        const auto previous = state.exchange(State::Finished);
        if(previous == State::Held)
        {
            if(!thread.Resume())
            {
                state.store(State::Held);
                return false;
            }
            return true;
        }
        return previous == State::Starting;
    }

  private:
    enum class State
    {
        Starting,
        Held,
        Finished
    };
    std::atomic<State> state{ State::Starting };
};
} // namespace cxbx::kernel
