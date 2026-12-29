// SPDX-License-Identifier: MIT
#include "core/audio_engine.h"

#include <algorithm>
#include <cstdio>

namespace cxbx::audio
{
namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr std::uint64_t TicksPerSecond = 10000000;

std::uint64_t Now() noexcept
{
    using Tick = std::chrono::duration<std::uint64_t, std::ratio<1, TicksPerSecond>>;
    return std::chrono::duration_cast<Tick>(Clock::now().time_since_epoch()).count();
}
} // namespace

std::uint64_t AudioTimeline::Ticks(std::uint64_t frames) noexcept
{
    return frames / OutputRate * TicksPerSecond + frames % OutputRate * TicksPerSecond / OutputRate;
}

void AudioTimeline::Advance(std::uint64_t consumed) noexcept
{
    if(!stoppedAt.load() && consumed > played.load())
    {
        played.store(consumed);
    }
}

void AudioTimeline::ContinueSilently() noexcept
{
    std::uint64_t unset = 0;
    stoppedAt.compare_exchange_strong(unset, Now());
}

std::uint64_t AudioTimeline::PlaybackTicks() const noexcept
{
    const auto stopped = stoppedAt.load();
    return Ticks(played.load()) + (stopped ? Now() - stopped : 0);
}

AudioEngine::~AudioEngine()
{
    Stop();
}

void AudioEngine::Wake() noexcept
{
    if(!pending.exchange(true))
    {
        wake.release();
    }
}

bool AudioEngine::Wait(std::chrono::milliseconds timeout) noexcept
{
    if(!wake.try_acquire_for(timeout))
    {
        return false;
    }
    pending.store(false);
    return true;
}

void AudioEngine::OnPlayback(std::uint64_t consumed) noexcept
{
    progress.store(consumed);
    Wake();
}

bool AudioEngine::Start(OutputSource voices, OutputSource apu) noexcept
{
    if(apu)
    {
        apuSource.store(apu);
    }
    {
        const std::lock_guard lock(lifecycle);
        if(status.load() == Status::Idle)
        {
            status.store(Status::Opening);
            try
            {
                worker = std::thread(&AudioEngine::Run, this, voices);
            }
            catch(...)
            {
                status.store(Status::Silent);
            }
        }
        else if(apu && status.load() == Status::Silent)
        {
            Wake();
        }
    }

    // A slow device must never take over after the guest got the null device.
    const auto deadline = Clock::now() + timeouts.activation;
    while(status.load() == Status::Opening && Clock::now() < deadline)
    {
        std::this_thread::sleep_for(1ms);
    }
    Status expected = Status::Opening;
    if(status.compare_exchange_strong(expected, Status::Silent))
    {
        Wake();
    }
    return status.load() == Status::Running;
}

bool AudioEngine::StopFor(std::chrono::milliseconds timeout) noexcept
{
    const std::lock_guard lock(lifecycle);
    status.store(Status::Stopping);
    if(worker.joinable())
    {
        Wake();
        if(!finished.try_acquire_for(timeout))
        {
            return false;
        }
        worker.join();
    }
    return true;
}

void AudioEngine::Stop() noexcept
{
    const std::lock_guard lock(lifecycle);
    status.store(Status::Stopping);
    if(worker.joinable())
    {
        Wake();
        worker.join();
    }
}

void AudioEngine::Produce(OutputSource voices)
{
    if(!sink.Open(*this) || !Wait(timeouts.firstCallback))
    {
        return;
    }
    Status expected = Status::Opening;
    if(!status.compare_exchange_strong(expected, Status::Running))
    {
        return;
    }
    do
    {
        while(status.load() == Status::Running)
        {
            // A busy renderer may still be refilling when the next pull arrives.
            timeline.Advance(progress.load());
            const auto demand = sink.Demand();
            if(demand == AudioDemand::Failed)
            {
                return;
            }
            if(demand == AudioDemand::Full)
            {
                break;
            }
            MixBlock block{};
            rendered += BlockFrames;
            const auto end = AudioTimeline::Ticks(rendered);
            voices(block, end);
            if(auto apu = apuSource.load())
            {
                apu(block, end);
            }
            for(auto& sample : block)
            {
                sample = std::clamp(sample, -1.0f, 1.0f);
            }
            if(!sink.Submit(block))
            {
                return;
            }
        }
    } while(status.load() == Status::Running && Wait(timeouts.stall));
}

void AudioEngine::RunSilent()
{
    // DirectSound cursors use the steady clock. MCPX must still consume
    // stream descriptors so the guest can receive bank completions.
    while(status.load() == Status::Silent)
    {
        if(auto apu = apuSource.load())
        {
            const auto now = PlaybackTicks();
            const auto next = AudioTimeline::Ticks(rendered);
            if(next > now)
            {
                Wait(std::chrono::milliseconds((next - now + 9999) / 10000));
                continue;
            }
            // Skip long scheduling gaps instead of replaying stale DMA reads
            // in a burst. Preserve the cadence across ordinary timer jitter.
            if(now - next >= AudioTimeline::Ticks(BlockFrames))
            {
                rendered = now / AudioTimeline::Ticks(BlockFrames) * BlockFrames;
            }
            MixBlock discard{};
            rendered += BlockFrames;
            apu(discard, AudioTimeline::Ticks(rendered));
        }
        else
        {
            Wait(1s);
        }
    }
}

void AudioEngine::Run(OutputSource voices) noexcept
{
    try
    {
        Produce(voices);
    }
    catch(...)
    {
        std::fprintf(stderr, "AUDIO| Output worker failed\n");
    }
    timeline.Advance(progress.load());
    timeline.ContinueSilently();
    Status expected = Status::Running;
    if(status.compare_exchange_strong(expected, Status::Silent))
    {
        std::printf("AUDIO| Output stopped, switching to silent playback\n");
    }
    expected = Status::Opening;
    status.compare_exchange_strong(expected, Status::Silent);
    sink.Close();
    try
    {
        RunSilent();
    }
    catch(...)
    {
        std::fprintf(stderr, "AUDIO| Silent mixing failed\n");
    }
    finished.release();
}
} // namespace cxbx::audio
