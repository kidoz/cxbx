// SPDX-License-Identifier: MIT
#pragma once

#include "thread_suspension.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

namespace cxbx::kernel
{
struct GuestThreadState : ThreadSuspension
{
    GuestThreadState(std::uint32_t count, bool liveGuest)
        : ThreadSuspension(count), LiveGuest(liveGuest) {}

    std::int32_t BaseIncrement = 0;
    bool LiveGuest;
    bool Ready = false;
    enum class WaitState
    {
        Idle,
        WaitingAny,
        WaitingAll,
        NativeSlice,
        Interrupted
    };
    std::atomic_bool DispatcherSuspended{};
    WaitState Wait = WaitState::Idle;
    std::unique_ptr<void, void (*)(void*)> WaitEvent{ nullptr, nullptr };
};

// The host adapter resolves handle aliases to the same ID. Hold mutex across
// each state change and its host transition. Only the owning thread retires
// its entry, so SuspendSelf can release mutex while it waits on that entry.
class GuestThreadRegistry
{
  public:
    std::mutex mutex;

    void RegisterLocked(std::uint32_t id, std::uint32_t count);
    void YieldLocked(std::uint32_t id);
    void RetireLocked(std::uint32_t id);
    GuestThreadState* FindLocked(std::uint32_t id);
    GuestThreadState& ObserveLocked(std::uint32_t id, std::uint32_t hostCount);
    [[nodiscard]] std::uint32_t LiveCountLocked() const;

    // Trace callers borrow the entries only while holding mutex.
    [[nodiscard]] const auto& EntriesLocked() const { return entries; }

  private:
    std::map<std::uint32_t, GuestThreadState> entries;
};
} // namespace cxbx::kernel
