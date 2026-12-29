// SPDX-License-Identifier: MIT
#include "core/audio_output.h"
#include "apu_output.h"
#include <SDL3/SDL.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace
{
using namespace cxbx::audio;
using namespace std::chrono_literals;
std::atomic<std::uint64_t> rendered{};
std::atomic<bool> badTimestamp{};
bool recovering = false;
constexpr unsigned Page = 0x3000;

void Mix(MixBlock&, std::uint64_t end)
{
    const auto previous = rendered.exchange(end);
    // Resuming can skip a partial block as the device clock takes over.
    // Ordinary playback must stay on the block grid.
    if(end < previous + 100000 || end > previous + (recovering ? 300000 : 100000))
    {
        badTimestamp = true;
    }
}

bool Run(bool silent, bool recover)
{
    recovering = recover;
    if(recover && !SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "8192", SDL_HINT_OVERRIDE))
    {
        return false;
    }
    if(StartAudioOutput(Mix) == (silent || recover) || HasAudioMixer() == silent)
    {
        return false;
    }
    // Both banks must retire even when SDL cannot open a device. Attach
    // the real MCPX source after DirectSound has selected its clock.
    constexpr VoiceBuffer stream{ 0x5981e0e6, 0, 0, 0, 0x20, 0, 0 };
    for(unsigned bank = 0; bank < 2; ++bank)
    {
        SetStreamDescriptor(bank, false, Page);
        SetStreamDescriptor(bank, true, 0x00850002);
        SetStreamList(120, bank, (bank << 8u) | 1u);
    }
    PlayBuffer(120, stream);
    StartApuOutput();
    unsigned completed = 0;
    bool retry = false;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    std::uint64_t previous = 0;
    while(std::chrono::steady_clock::now() < deadline)
    {
        const auto played = PlaybackTicks();
        const auto mixed = rendered.load();
        const auto slack = recover ? 200000u : 0u;
        if(played < previous || badTimestamp || (silent ? mixed != 0 : (played > mixed + slack || mixed > played + 800000)))
        {
            return false;
        }
        unsigned voice, bank;
        while(TakeStreamCompletion(voice, bank))
        {
            if(voice != 120 || bank != completed++)
            {
                return false;
            }
        }
        if(recover && !retry && played >= 3000000 && mixed && completed == 2)
        {
            retry = SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "480", SDL_HINT_OVERRIDE);
        }
        if(played >= (recover ? 22000000u : 3000000u) && completed == 2)
        {
            return (!recover || retry) && StartAudioOutput(Mix) != silent;
        }
        previous = played;
        std::this_thread::sleep_for(2ms);
    }
    return false;
}
} // namespace

extern "C" bool EmuCopyLockedAudioBytes(std::uint32_t physical, void* dest, std::uint32_t bytes)
{
    if(physical != Page || bytes != 8)
    {
        return false;
    }
    std::memset(dest, 0, bytes);
    return true;
}

int main(int argc, char** argv)
{
    InitializeAudioOutput();
    const bool ok = Run(argc > 1 && !std::strcmp(argv[1], "silent"), argc > 1 && !std::strcmp(argv[1], "recover"));
    ShutdownAudioOutput();
    if(!ok)
    {
        std::fprintf(stderr, "rendered=%llu played=%llu\n", rendered.load(), PlaybackTicks());
    }
    return ok ? 0 : 1;
}
