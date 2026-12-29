// SPDX-License-Identifier: MIT
#pragma once

#include "core/audio_output.h"
#include <atomic>
#include <chrono>
#include <mutex>
#include <semaphore>
#include <thread>

namespace cxbx::audio
{
class AudioTimeline
{
  public:
    static std::uint64_t Ticks(std::uint64_t frames) noexcept;
    std::uint64_t PlaybackTicks() const noexcept;
    void Advance(std::uint64_t consumed) noexcept;
    void ContinueSilently() noexcept;
    std::uint64_t Resume(std::uint64_t rendered) noexcept;

  private:
    mutable std::mutex mutex;
    std::uint64_t played{};
    std::uint64_t stoppedAt{};
};

class AudioEngine;
enum class AudioDemand
{
    Ready,
    Full,
    Failed
};

class AudioSink
{
  public:
    virtual ~AudioSink() = default;
    // Called on the producer thread. Close must drain callbacks even when
    // Open only partially succeeded.
    virtual bool Open(AudioEngine& engine) = 0;
    virtual bool CanRetry() const noexcept { return true; }
    virtual AudioDemand Demand() const noexcept = 0;
    virtual bool Submit(const MixBlock& block) noexcept = 0;
    virtual void Close() noexcept = 0;
};

class AudioEngine
{
  public:
    struct Timeouts
    {
        std::chrono::milliseconds activation{ 3000 };
        std::chrono::milliseconds firstCallback{ 2000 };
        std::chrono::milliseconds stall{ 1000 };
        std::chrono::milliseconds retry{ 1000 };
    };
    explicit AudioEngine(AudioSink& output) noexcept : sink(output) {}
    AudioEngine(AudioSink& output, Timeouts limits) noexcept : sink(output), timeouts(limits) {}
    ~AudioEngine();

    bool Start(OutputSource voices, OutputSource apu = nullptr) noexcept;
    bool HasMixer() const noexcept;
    void Stop() noexcept;
    bool StopFor(std::chrono::milliseconds timeout) noexcept;
    std::uint64_t PlaybackTicks() const noexcept { return timeline.PlaybackTicks(); }

    // Only the device callback publishes consumption. Count input frames
    // removed by previous pulls, excluding any device-generated silence.
    void OnPlayback(std::uint64_t consumed) noexcept;

  private:
    enum class Status
    {
        Idle,
        Opening,
        Running,
        Silent,
        Failed,
        Stopping
    };
    void Run(OutputSource voices) noexcept;
    void Produce(OutputSource voices, std::uint64_t base);
    void RunSilent(OutputSource voices, std::stop_token stop);
    void Render(OutputSource voices, MixBlock& block);
    void Wake() noexcept;
    bool Wait(std::chrono::milliseconds timeout) noexcept;

    AudioSink& sink;
    Timeouts timeouts;
    AudioTimeline timeline;
    std::mutex lifecycle;
    std::thread worker;
    std::atomic<Status> status{ Status::Idle };
    std::atomic<OutputSource> apuSource{};
    std::atomic<std::uint64_t> progress{};
    std::atomic<bool> pulled{};
    std::atomic<bool> pending{};
    std::binary_semaphore wake{ 0 };
    std::binary_semaphore finished{ 0 };
    std::uint64_t rendered = 0;
};
} // namespace cxbx::audio
