// SPDX-License-Identifier: MIT
#include "core/audio_poller.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <semaphore>

namespace
{
using namespace std::chrono_literals;

struct Entry
{
    std::counting_semaphore<> ready{ 0 };
    std::atomic<unsigned> calls{};
    bool recurring = false;
};

bool Poll(Entry& entry)
{
    ++entry.calls;
    entry.ready.release();
    return entry.recurring;
}

bool TestPolling()
{
    Entry packet;
    Entry buffer;
    buffer.recurring = true;
    cxbx::audio::AudioPoller<Entry> poller(2ms, Poll);
    poller.SetEnabled(false);
    if(!poller.Add(packet) || !poller.Add(buffer) || !poller.Add(buffer))
    {
        return false;
    }
    poller.PollAll();
    poller.PollAll();
    if(packet.calls != 1 || buffer.calls != 2)
    {
        return false;
    }
    poller.Remove(buffer);
    poller.SetEnabled(true);

    packet.ready.acquire();
    // Re-arm the same stream after each completion, including after the
    // worker has gone idle with an empty list.
    for(unsigned i = 0; i < 10; ++i)
    {
        if(!poller.Add(packet) || !packet.ready.try_acquire_for(3s))
        {
            return false;
        }
    }

    // A removal can race a timer pass. Once it returns, both manual and
    // background polling must leave the retired entry alone.
    if(!poller.Add(buffer) || !poller.Add(packet))
    {
        return false;
    }
    if(!packet.ready.try_acquire_for(3s))
    {
        return false;
    }
    poller.Remove(buffer);
    const auto count = buffer.calls.load();
    poller.PollAll();
    return buffer.calls == count && packet.calls == 12;
}
} // namespace

int main()
try
{
    return TestPolling() ? 0 : 1;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 2;
}
