// SPDX-License-Identifier: MIT
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <shared_mutex>

namespace cxbx::dsound
{
// Intrusive stream list. The list itself does not own a reference. Pinning
// a stream and dropping its last reference must be mutually exclusive.
template <class State>
class StreamRegistry
{
  public:
    // Keep the existing counter layout in the guest-facing stream.
    static std::int32_t AddRef(auto* stream)
    {
        return ++std::atomic_ref(stream->EmuRefCount);
    }

    void Register(State* state)
    {
        const std::unique_lock lock(mutex);
        state->Next = head;
        head = state;
    }

    // The caller holds a reference to current until after acquiring its
    // successor. Pumping may invoke a guest callback and must run unlocked.
    State* PinNext(State* current = nullptr)
    {
        const std::shared_lock lock(mutex);
        State* next = current ? current->Next : head;
        if(next)
        {
            AddRef(next->Owner);
        }
        return next;
    }

    // Returning zero gives the caller exclusive responsibility for cleanup.
    // Never hold the list lock while acquiring the routing lock or draining timers.
    std::int32_t Release(State* state)
    {
        const std::unique_lock lock(mutex);
        const auto count = --std::atomic_ref(state->Owner->EmuRefCount);
        if(count == 0)
        {
            State** link = &head;
            while(*link && *link != state)
            {
                link = &(*link)->Next;
            }
            if(*link)
            {
                *link = state->Next;
                state->Next = nullptr;
            }
        }
        return count;
    }

    // Only for non-reentrant operations that do not outlive the lock.
    template <class Visitor>
    void ForEachLocked(Visitor visit)
    {
        const std::shared_lock lock(mutex);
        for(State* state = head; state; state = state->Next)
        {
            visit(state);
        }
    }

    // Guest method calls already own a reference. Accept interior interface
    // pointers as well as the stream's base address.
    auto Resolve(const void* pointer)
    {
        const std::shared_lock lock(mutex);
        const auto candidate = reinterpret_cast<std::uintptr_t>(pointer);
        for(State* state = head; state; state = state->Next)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(state->Owner);
            if(candidate >= base && candidate - base < sizeof(*state->Owner))
            {
                return state->Owner;
            }
        }
        return static_cast<decltype(head->Owner)>(nullptr);
    }

  private:
    std::shared_mutex mutex;
    State* head = nullptr;
};
} // namespace cxbx::dsound
