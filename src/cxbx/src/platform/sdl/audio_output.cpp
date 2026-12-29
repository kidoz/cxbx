// SPDX-License-Identifier: MIT
#include "core/audio_engine.h"
#include "core/environment.h"
#include <SDL3/SDL.h>
#include <cstdio>
#include <new>
#ifdef _WIN32
#include <windows.h>
#endif

namespace cxbx::audio
{
namespace
{
constexpr int FrameBytes = 2 * sizeof(float);
constexpr int MaxPeriod = OutputRate / 10;

std::uint64_t ThreadCpuTicks() noexcept
{
#ifdef _WIN32
    FILETIME creation{}, exit{}, kernel{}, user{};
    if(GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user))
    {
        const auto ticks = [](FILETIME time)
        {
            return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32u) | time.dwLowDateTime;
        };
        return ticks(kernel) + ticks(user);
    }
#endif
    return 0;
}

struct SdlSink final : AudioSink
{
    bool initialized = false;
    SDL_AudioStream* stream{};
    AudioEngine* engine{};
    // Protected by SDL's stream lock. The input format never changes.
    std::uint64_t submitted = 0;
    std::uint64_t consumed = 0;
    std::atomic<int> period{ 0 };
    bool stats = false;
    std::atomic<unsigned> underruns{};
    std::uint64_t nextReport{}, previousCpu{};

    bool CanRetry() const noexcept override { return initialized; }

    static void SDLCALL Pull(void* context, SDL_AudioStream* stream, int additional, int total) noexcept
    {
        auto& self = *static_cast<SdlSink*>(context);
        // SDL holds its device and stream locks here, before the next pull.
        // Queued bytes are unconverted input, even on a resampling device.
        const int queued = SDL_GetAudioStreamQueued(stream);
        if(queued < 0 || queued % FrameBytes || static_cast<unsigned>(queued / FrameBytes) > self.submitted - self.consumed ||
           total < 0 || total % FrameBytes || total / FrameBytes > MaxPeriod)
        {
            self.period.store(-1);
        }
        else if(self.period.load() >= 0)
        {
            self.consumed = self.submitted - queued / FrameBytes;
            if(self.stats && self.submitted && additional > 0)
            {
                ++self.underruns;
            }
            // A default device switch can change demand without reopening.
            if(total)
            {
                self.period.store(total / FrameBytes);
            }
        }
        self.engine->OnPlayback(self.consumed);
    }

    bool Open(AudioEngine& owner) override
    {
        if(!initialized)
        {
            return false;
        }
        engine = &owner;
        submitted = consumed = 0;
        underruns.store(0);
        nextReport = OutputRate;
        if(stats)
        {
            previousCpu = ThreadCpuTicks();
        }
        const SDL_AudioSpec format{ SDL_AUDIO_F32, 2, OutputRate };
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, Pull, this);
        SDL_AudioSpec device{};
        int frames = 0;
        if(!stream || !SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &device, &frames) ||
           frames <= 0 || device.freq <= 0)
        {
            std::fprintf(stderr, "AUDIO| SDL3 open failed: %s\n", SDL_GetError());
            return false;
        }
        const auto demand = (static_cast<std::int64_t>(frames) * OutputRate + device.freq - 1) / device.freq;
        if(demand > MaxPeriod)
        {
            std::fprintf(stderr, "AUDIO| SDL3 device period exceeds 100 ms\n");
            return false;
        }
        period.store(static_cast<int>(demand));
        if(!SDL_ResumeAudioStreamDevice(stream))
        {
            std::fprintf(stderr, "AUDIO| SDL3 resume failed: %s\n", SDL_GetError());
            return false;
        }
        std::printf("AUDIO| SDL3 %s stereo %u Hz device=%d Hz period=%d\n",
                    SDL_GetCurrentAudioDriver(), OutputRate, device.freq, frames);
        return true;
    }

    AudioDemand Demand() const noexcept override
    {
        const int queued = SDL_GetAudioStreamQueued(stream);
        const int request = period.load();
        if(request <= 0 || queued < 0 || queued % FrameBytes)
        {
            return AudioDemand::Failed;
        }
        // Keep the existing 20 ms cap for small periods. Larger pulls need
        // one full request plus a mixer block, rounded up to whole blocks.
        const int available = queued / FrameBytes;
        constexpr int block = BlockFrames;
        const bool refill = request <= block ? available <= block : available < request + block;
        return refill ? AudioDemand::Ready : AudioDemand::Full;
    }

    bool Submit(const MixBlock& block) noexcept override
    {
        // Publish the count and data together. Mixing and device control
        // never run under this lock.
        if(!SDL_LockAudioStream(stream))
        {
            return false;
        }
        const bool ok = SDL_PutAudioStreamData(stream, block.data(), sizeof(block));
        if(ok)
        {
            submitted += BlockFrames;
        }
        const bool report = stats && submitted >= nextReport;
        // The last callback observed the queue before its pull. Sample
        // the current depth here so we don't include the previous period.
        const int queued = report ? SDL_GetAudioStreamQueued(stream) / FrameBytes : 0;
        SDL_UnlockAudioStream(stream);
        if(report)
        {
            const auto cpu = ThreadCpuTicks();
            std::printf("AUDIO| SDL3 queued_frames=%d queued_ms=%.2f period_frames=%d underruns=%u producer_cpu_ms=%.2f\n",
                        queued, queued * 1000.0 / OutputRate, period.load(), underruns.load(),
                        static_cast<double>(cpu - previousCpu) / 10000.0);
            previousCpu = cpu;
            nextReport += OutputRate;
        }
        return ok;
    }

    void Close() noexcept override
    {
        if(stream)
        {
            SDL_SetAudioStreamGetCallback(stream, nullptr, nullptr);
            SDL_DestroyAudioStream(stream);
            stream = nullptr;
        }
    }
};

// One guest per process. Forced exit can abandon a driver call, so never
// join the worker from a global destructor under the DLL loader lock.
struct Session
{
    SdlSink sink;
    AudioEngine engine{ sink };
};
Session* session{};
} // namespace

void InitializeAudioOutput() noexcept
{
    if(session)
    {
        return;
    }
    session = new(std::nothrow) Session;
    if(!session)
    {
        return;
    }
    session->sink.stats = platform::HasEnvironment("CXBX_AUDIO_STATS");
    session->sink.initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if(!session->sink.initialized)
    {
        std::fprintf(stderr, "AUDIO| SDL3 initialization failed: %s\n", SDL_GetError());
    }
}

void ShutdownAudioOutput() noexcept
{
    if(session && session->engine.StopFor(std::chrono::milliseconds(250)) &&
       session->sink.initialized && SDL_IsMainThread())
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        session->sink.initialized = false;
    }
}

bool StartAudioOutput(OutputSource voices, OutputSource apu) noexcept
{
    return session && session->engine.Start(voices, apu);
}

bool HasAudioMixer() noexcept
{
    return session && session->engine.HasMixer();
}

std::uint64_t PlaybackTicks() noexcept
{
    return session ? session->engine.PlaybackTicks() : 0;
}
} // namespace cxbx::audio
