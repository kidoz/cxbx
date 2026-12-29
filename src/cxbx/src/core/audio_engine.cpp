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
    const std::lock_guard lock(mutex);
    if(!stoppedAt)
    {
        played = std::max(played, consumed);
    }
}

void AudioTimeline::ContinueSilently() noexcept
{
    const std::lock_guard lock(mutex);
    if(!stoppedAt)
    {
        stoppedAt = Now();
    }
}

std::uint64_t AudioTimeline::Resume(std::uint64_t rendered) noexcept
{
    const std::lock_guard lock(mutex);
    const auto ticks = Ticks(played) + (stoppedAt ? Now() - stoppedAt : 0);
    // Round up to a source frame so a concurrent cursor read never rewinds.
    const auto elapsed = ticks / TicksPerSecond * OutputRate +
                         (ticks % TicksPerSecond * OutputRate + TicksPerSecond - 1) / TicksPerSecond;
    played = std::max(rendered, elapsed);
    stoppedAt = 0;
    return played;
}

std::uint64_t AudioTimeline::PlaybackTicks() const noexcept
{
    const std::lock_guard lock(mutex);
    return Ticks(played) + (stoppedAt ? Now() - stoppedAt : 0);
}

bool AudioEngine::HasMixer() const noexcept
{
    const auto current = status.load();
    return current == Status::Running || (current == Status::Silent && sink.CanRetry());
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
    pulled.store(true);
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
                status.store(Status::Failed);
            }
        }
    }

    // Bound the guest wait even if a driver blocks inside Open.
    const auto deadline = Clock::now() + timeouts.activation;
    while(status.load() == Status::Opening && Clock::now() < deadline)
    {
        std::this_thread::sleep_for(1ms);
    }
    Status expected = Status::Opening;
    if(status.compare_exchange_strong(expected, Status::Silent))
    {
        timeline.ContinueSilently();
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

void AudioEngine::Render(OutputSource voices, MixBlock& block)
{
    rendered += BlockFrames;
    const auto end = AudioTimeline::Ticks(rendered);
    if(voices)
    {
        voices(block, end);
    }
    if(auto apu = apuSource.load())
    {
        apu(block, end);
    }
}

void AudioEngine::Produce(OutputSource voices, std::uint64_t base)
{
    do
    {
        while(status.load() == Status::Running)
        {
            // A busy renderer may still be refilling when the next pull arrives.
            timeline.Advance(base + progress.load());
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
            Render(voices, block);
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

void AudioEngine::RunSilent(OutputSource voices, std::stop_token stop)
{
    // Keep voice phases and MCPX bank completions moving even during slow
    // device calls. Only one thread may own the render cursor at a time.
    while(!stop.stop_requested() && status.load() == Status::Silent)
    {
        const auto now = PlaybackTicks();
        const auto next = AudioTimeline::Ticks(rendered);
        if(next > now || (!voices && !apuSource.load()))
        {
            const auto delay = next > now ? std::chrono::milliseconds((next - now + 9999) / 10000) : 10ms;
            std::this_thread::sleep_for(std::min(10ms, delay));
            continue;
        }
        if(now - next >= AudioTimeline::Ticks(BlockFrames))
        {
            rendered = now / AudioTimeline::Ticks(BlockFrames) * BlockFrames;
        }
        MixBlock discard{};
        Render(voices, discard);
    }
}

void AudioEngine::Run(OutputSource voices) noexcept
{
    try
    {
        std::jthread silent;
        while(status.load() != Status::Stopping)
        {
            // Close drained the previous stream before we reset its counters.
            progress.store(0);
            pulled.store(false);
            if(sink.Open(*this) && Wait(timeouts.firstCallback) && pulled.load())
            {
                std::uint64_t base = 0;
                const bool recovering = silent.joinable();
                if(recovering)
                {
                    silent.request_stop();
                    silent.join();
                    base = timeline.Resume(rendered);
                    rendered = base;
                }
                auto expected = recovering ? Status::Silent : Status::Opening;
                if(status.compare_exchange_strong(expected, Status::Running))
                {
                    if(recovering)
                    {
                        std::printf("AUDIO| Playback resumed\n");
                    }
                    Produce(voices, base);
                    timeline.Advance(base + progress.load());
                }
            }

            timeline.ContinueSilently();
            auto expected = Status::Running;
            if(status.compare_exchange_strong(expected, Status::Silent))
            {
                std::printf("AUDIO| Output stopped, switching to silent playback\n");
            }
            expected = Status::Opening;
            status.compare_exchange_strong(expected, Status::Silent);
            if(status.load() == Status::Silent && !silent.joinable() && sink.CanRetry())
            {
                silent = std::jthread([this, voices](std::stop_token stop)
                                      { RunSilent(voices, stop); });
            }
            sink.Close();
            if(!sink.CanRetry())
            {
                RunSilent(nullptr, {});
                break;
            }
            // Discard any final callback wake before waiting for a retry.
            if(pending.load())
            {
                Wait(0ms);
            }
            if(status.load() == Status::Silent)
            {
                Wait(timeouts.retry);
            }
        }
    }
    catch(...)
    {
        timeline.ContinueSilently();
        sink.Close();
        status.store(Status::Failed);
        std::fprintf(stderr, "AUDIO| Output worker failed\n");
    }
    finished.release();
}
} // namespace cxbx::audio
