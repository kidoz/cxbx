// SPDX-License-Identifier: MIT
#include "core/audio_engine.h"
#include <cstdio>
#include <cstdlib>

namespace
{
using namespace cxbx::audio;
using namespace std::chrono_literals;

void Check(bool ok, const char* message)
{
    if(!ok)
    {
        std::fprintf(stderr, "%s\n", message);
        std::exit(1);
    }
}

std::atomic<unsigned> apuCalls{};
void Voices(MixBlock& block, std::uint64_t end)
{
    block[0] = 0.75f;
    block[1] = -1.5f;
    block[2] = static_cast<float>(end) / 1000000;
}
void Apu(MixBlock& block, std::uint64_t)
{
    ++apuCalls;
    block[0] += 0.75f;
}

struct Sink final : AudioSink
{
    std::binary_semaphore unblock{ 0 }, closed{ 0 };
    mutable std::binary_semaphore submitted{ 0 };
    std::atomic<bool> ready{ true };
    bool failOpen = false, delayOpen = false, failWrite = false, noCallback = false;
    unsigned opens = 0;
    MixBlock last{};
    AudioEngine* owner{};

    bool Open(AudioEngine& engine) override
    {
        ++opens;
        owner = &engine;
        if(delayOpen)
        {
            unblock.acquire();
        }
        if(!failOpen && !noCallback)
        {
            engine.OnPlayback(0);
        }
        return !failOpen;
    }
    void Pull(unsigned frames)
    {
        ready = true;
        owner->OnPlayback(frames);
    }
    AudioDemand Demand() const noexcept override
    {
        if(ready)
        {
            return AudioDemand::Ready;
        }
        // Let the test issue another pull only after the producer has
        // observed a full queue and finished reading the previous command.
        submitted.release();
        return AudioDemand::Full;
    }
    bool Submit(const MixBlock& block) noexcept override
    {
        ready = false;
        last = block;
        if(failWrite)
        {
            submitted.release();
            return false;
        }
        return true;
    }
    void Close() noexcept override { closed.release(); }
};

void TestMix(bool apuFirst)
{
    Sink sink;
    AudioEngine engine(sink);
    Check(engine.Start(Voices, apuFirst ? Apu : nullptr), "start");
    Check(sink.submitted.try_acquire_for(2s), "first block");
    Check(sink.last[0] == (apuFirst ? 1.f : 0.75f) && sink.last[1] == -1 && sink.last[2] == 0.1f, "first mix");
    Check(engine.PlaybackTicks() == 0, "queued blocks must not advance playback");
    Check(engine.Start(Voices, apuFirst ? nullptr : Apu), "shared output");
    sink.Pull(240);
    Check(sink.submitted.try_acquire_for(2s), "second block");
    Check(sink.last[0] == 1 && sink.last[2] == 0.2f && engine.PlaybackTicks() == 50000, "partial pull and late source");
    sink.Pull(240);
    Check(sink.submitted.try_acquire_for(2s) && engine.PlaybackTicks() == 50000, "starvation silence");
    engine.Stop();
    Check(sink.closed.try_acquire() && sink.opens == 1 && !engine.Start(Voices), "one lifetime");
}

void TestFailures()
{
    const AudioEngine::Timeouts fast{ 500ms, 40ms, 40ms };
    {
        Sink sink;
        sink.failOpen = true;
        AudioEngine engine(sink, fast);
        Check(!engine.Start(Voices), "open failure");
        apuCalls = 0;
        Check(!engine.Start(Voices, Apu), "silent APU attachment");
        const auto limit = std::chrono::steady_clock::now() + 2s;
        while(apuCalls < 2 && std::chrono::steady_clock::now() < limit)
        {
            std::this_thread::sleep_for(1ms);
        }
        Check(apuCalls >= 2 && engine.PlaybackTicks() > 0, "silent bank consumption");
    }
    {
        Sink sink;
        sink.delayOpen = true;
        AudioEngine engine(sink, { 30ms, 500ms, 500ms });
        Check(!engine.Start(Voices), "activation deadline");
        sink.unblock.release();
        Check(sink.closed.try_acquire_for(2s) && !engine.Start(Voices) && !sink.submitted.try_acquire(), "late activation");
    }
    {
        Sink sink;
        sink.delayOpen = true;
        AudioEngine engine(sink, { 30ms, 500ms, 500ms });
        Check(!engine.Start(Voices) && !engine.StopFor(1ms), "bounded shutdown with pending device open");
        sink.unblock.release();
        Check(engine.StopFor(2s) && sink.closed.try_acquire(), "drain late driver callback");
    }
    {
        Sink sink;
        sink.noCallback = true;
        AudioEngine engine(sink, fast);
        Check(!engine.Start(Voices) && sink.closed.try_acquire_for(2s), "first callback deadline");
    }
    for(bool failedWrite : { false, true })
    {
        Sink sink;
        AudioEngine engine(sink, fast);
        Check(engine.Start(Voices) && sink.submitted.try_acquire_for(2s), "running before loss");
        sink.failWrite = failedWrite;
        sink.Pull(480);
        Check(sink.submitted.try_acquire_for(2s) && sink.closed.try_acquire_for(2s), "write failure or callback stall");
        const auto atLoss = engine.PlaybackTicks();
        std::this_thread::sleep_for(2ms);
        Check(atLoss >= 100000 && engine.PlaybackTicks() > atLoss && !engine.Start(Voices), "continuous fallback");
    }
}
} // namespace
int main()
{
    AudioTimeline clock;
    clock.Advance(480);
    clock.Advance(240);
    Check(clock.PlaybackTicks() == 100000, "playback cannot rewind");
    clock.ContinueSilently();
    clock.Advance(4800000);
    Check(clock.PlaybackTicks() < 10000000, "late callbacks cannot take over silent playback");
    TestMix(false);
    TestMix(true);
    TestFailures();
    return 0;
}
