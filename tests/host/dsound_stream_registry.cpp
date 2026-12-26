// SPDX-License-Identifier: MIT
#include "dsound_stream_registry.h"

#include <array>
#include <atomic>
#include <barrier>
#include <cstdio>
#include <thread>

struct Stream
{
    volatile LONG EmuRefCount = 1;
};

struct State
{
    Stream* Owner;
    State* Next = nullptr;
};

// Give each pump a pinned head before the owning thread releases all
// streams. A pump can be the last owner and reclaim storage immediately.
static bool StressDestruction()
{
    constexpr unsigned rounds = 128;
    constexpr unsigned batch = 32;
    cxbx::dsound::StreamRegistry<State> streams;
    std::barrier step(3);
    std::atomic_uint destroyed{ 0 };
    std::atomic_bool valid{ true };
    const auto release = [&](State* state)
    {
        if(streams.Release(state) == 0)
        {
            delete state->Owner;
            delete state;
            ++destroyed;
        }
    };
    const auto pump = [&]
    {
        for(unsigned round = 0; round < rounds; ++round)
        {
            step.arrive_and_wait();
            State* current = streams.PinNext();
            if(!current)
                valid = false;
            step.arrive_and_wait();
            while(current)
            {
                if(streams.Resolve(current->Owner) != current->Owner)
                    valid = false;
                State* next = streams.PinNext(current);
                release(current);
                current = next;
            }
            step.arrive_and_wait();
        }
    };

    std::thread first(pump), second(pump);
    for(unsigned round = 0; round < rounds; ++round)
    {
        std::array<State*, batch> owners{};
        for(auto& state : owners)
        {
            state = new State{ new Stream };
            streams.Register(state);
        }
        step.arrive_and_wait();
        step.arrive_and_wait();
        for(auto* state : owners)
            release(state);
        step.arrive_and_wait();
        if(streams.PinNext() || destroyed != (round + 1) * batch)
            valid = false;
    }
    first.join();
    second.join();
    return valid;
}

int main()
{
    cxbx::dsound::StreamRegistry<State> streams;
    Stream first, second, last;
    State a{ &first }, b{ &second }, c{ &last };
    streams.Register(&c);
    streams.Register(&b);
    streams.Register(&a);
    if(streams.Resolve(reinterpret_cast<char*>(&first) + 1) != &first)
    {
        return 1;
    }

    std::barrier step(2);
    bool ok = true;
    const auto traverse = [&]
    {
        State* current = streams.PinNext();
        ok &= current == &a;
        step.arrive_and_wait();
        step.arrive_and_wait();

        // The middle stream reached zero, but cleanup has not run yet.
        // Advancing from the pinned head must skip it.
        State* next = streams.PinNext(current);
        ok &= next == &c && streams.Resolve(&second) == nullptr;
        ok &= streams.Release(current) == 0;
        step.arrive_and_wait();
        step.arrive_and_wait();

        ok &= streams.PinNext(next) == nullptr;
        ok &= streams.Release(next) == 0;
    };
    std::thread pump(traverse);
    step.arrive_and_wait();
    bool released = streams.Release(&a) == 1;
    released &= streams.Release(&b) == 0;
    step.arrive_and_wait();
    step.arrive_and_wait();
    released &= streams.Release(&c) == 1;
    step.arrive_and_wait();
    pump.join();

    if(!ok || !released || streams.PinNext() || first.EmuRefCount || second.EmuRefCount || last.EmuRefCount)
    {
        std::puts("Stream traversal lost a live owner or revived a released stream");
        return 1;
    }
    if(!StressDestruction())
    {
        std::puts("Concurrent pumps failed to retire every stream exactly once");
        return 2;
    }
    return 0;
}
