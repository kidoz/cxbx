#include "rtaudio_output.h"
#include <RtAudio.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <semaphore>
#include <thread>

namespace cxbx::audio
{
namespace
{
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
enum class Status
{
    Idle,
    Opening,
    Running,
    Silent
};

// The runtime runs one guest per process. Keep a single endpoint across
// repeated DirectSoundCreate/Release calls and share it with the APU.
std::atomic<Status> status{ Status::Idle };
std::atomic<OutputSource> apuSource{};
std::atomic<std::uint64_t> playedFrames{};
std::atomic<std::uint64_t> stoppedAt{};

std::uint64_t Ticks(std::uint64_t frames) noexcept
{
    return frames * 10000000 / OutputRate;
}

std::uint64_t Now() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count() / 100;
}

struct Endpoint
{
    AudioQueue queue;
    std::counting_semaphore<> wake{ 0 };
    std::uint64_t delivered = 0;

    static int Fill(void* output, void*, unsigned frames, double, RtAudioStreamStatus, void* context) noexcept
    {
        auto& self = *static_cast<Endpoint*>(context);
        // Estimate playback at the previous callback boundary. Don't count
        // the producer's queued blocks or frames of underrun silence.
        playedFrames.store(self.delivered, std::memory_order_release);
        self.delivered += self.queue.Read(static_cast<float*>(output), frames);
        self.wake.release();
        return 0;
    }

    void Run(OutputSource voices)
    {
        RtAudio device;
        if(!device.getDeviceCount())
        {
            return;
        }
        RtAudio::StreamParameters params{};
        params.deviceId = device.getDefaultOutputDevice();
        params.nChannels = 2;
        unsigned frames = BlockFrames;
        if(device.openStream(&params, nullptr, RTAUDIO_FLOAT32, OutputRate, &frames, Fill, this) != RTAUDIO_NO_ERROR ||
           device.startStream() != RTAUDIO_NO_ERROR || !wake.try_acquire_for(2s))
        {
            return;
        }
        Status expected = Status::Opening;
        if(!status.compare_exchange_strong(expected, Status::Running))
        {
            return;
        }
        std::printf("AUDIO| RtAudio %s stereo %u Hz callback=%u\n",
                    RtAudio::getApiName(device.getCurrentApi()).c_str(), OutputRate, frames);
        std::uint64_t mixed = 0;
        do
        {
            while(!queue.Full())
            {
                MixBlock block{};
                mixed += BlockFrames;
                voices(block, Ticks(mixed));
                if(auto apu = apuSource.load())
                {
                    apu(block, Ticks(mixed));
                }
                for(auto& sample : block)
                {
                    sample = std::clamp(sample, -1.0f, 1.0f);
                }
                if(!queue.Push(block))
                {
                    break;
                }
            }
        } while(wake.try_acquire_for(1s));

        // Keep guest events and packet completions moving if the endpoint
        // disappears. Publish this before a potentially slow driver close.
        stoppedAt.store(Now());
        status.store(Status::Silent);
        std::printf("AUDIO| RtAudio callback stopped, switching to silent playback\n");
    }
};

void Worker(OutputSource voices) noexcept
{
    try
    {
        Endpoint endpoint;
        endpoint.Run(voices);
    }
    catch(...)
    {
        std::fprintf(stderr, "AUDIO| RtAudio worker failed, switching to silent playback\n");
    }
    if(!stoppedAt.load())
    {
        stoppedAt.store(Now());
    }
    status.store(Status::Silent);
}
} // namespace

std::uint64_t PlaybackTicks() noexcept
{
    const auto stopped = stoppedAt.load();
    return Ticks(playedFrames.load()) + (stopped ? Now() - stopped : 0);
}

bool StartAudioOutput(OutputSource voices, OutputSource apu) noexcept
{
    if(apu)
    {
        apuSource.store(apu);
    }
    Status expected = Status::Idle;
    if(status.compare_exchange_strong(expected, Status::Opening))
    {
        try
        {
            std::thread(Worker, voices).detach();
        }
        catch(...)
        {
            status.store(Status::Silent);
        }
    }

    // Audio service activation can block. A worker finishing after the
    // timeout cannot replace the silent device the guest has received.
    const auto deadline = Clock::now() + 3s;
    while(status.load() == Status::Opening && Clock::now() < deadline)
    {
        std::this_thread::sleep_for(1ms);
    }
    expected = Status::Opening;
    status.compare_exchange_strong(expected, Status::Silent);
    return status.load() == Status::Running;
}
} // namespace cxbx::audio
