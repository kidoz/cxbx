// SPDX-License-Identifier: MIT
#include "dsound_stream_registry.h"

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
    return 0;
}
