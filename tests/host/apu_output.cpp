// SPDX-License-Identifier: MIT
// Exercise the real APU command and mixing paths with an in-memory output
// sink and a single readable guest page.
#include "apu_output.h"
#include "rtaudio_output.h"

#include <algorithm>
#include <array>
#include <barrier>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <thread>

namespace
{
cxbx::audio::OutputSource render = nullptr;
constexpr std::array<std::int16_t, 4> samples{ 16384, -16384, 8192, -8192 };
constexpr unsigned page = 0x3000;
} // namespace

namespace cxbx::audio
{
bool StartAudioOutput(OutputSource voices, OutputSource apu) noexcept
{
    render = apu;
    return voices && apu;
}
} // namespace cxbx::audio

extern "C" bool EmuCopyLockedAudioBytes(std::uint32_t physical, void* dest, std::uint32_t bytes)
{
    if(physical != page || bytes != sizeof(samples))
    {
        return false;
    }
    std::memcpy(dest, samples.data(), bytes);
    return true;
}

int main()
try
{
    using namespace cxbx::audio;
    StartApuOutput();
    if(!render)
    {
        return 1;
    }

    // Loop on the second stereo frame. The mixer preserves the first
    // source's samples and adds the APU at half scale.
    constexpr VoiceBuffer voice{ 0x5a01e0e6, 0, 1, 1, 0x20, 0, 0 };
    SetVoicePage(0, page);
    PlayBuffer(0, voice);
    MixBlock block{};
    block[0] = 0.125f;
    render(block, 0);
    if(block[0] != 0.375f || block[1] != -0.25f || block[2] != 0.125f || block.back() != -0.125f)
    {
        return 2;
    }
    SetBufferVolume(0, 0xfff0);
    block.fill(0);
    render(block, 0);
    if(block[0] != 0 || block[1] != -0.125f)
    {
        return 3;
    }

    // Publish new commands concurrently with the single output producer.
    {
        std::barrier start(2);
        const auto publish = [&]
        {
            for(unsigned i = 0; i < 64; ++i)
            {
                start.arrive_and_wait();
                StopBuffer(0);
                SetVoicePage(0, page);
                PlayBuffer(0, voice);
            }
        };
        std::jthread commands(publish);
        for(unsigned i = 0; i < 64; ++i)
        {
            start.arrive_and_wait();
            block.fill(0);
            render(block, 0);
        }
    }

    StopBuffer(0);
    block.fill(0);
    render(block, 0);
    if(std::any_of(block.begin(), block.end(), [](float value)
                   { return value != 0; }))
    {
        return 4;
    }

    // Replaying the same voice resets the cursor. An unmapped page ends it.
    PlayBuffer(0, voice);
    render(block, 0);
    if(block[0] != 0.25f)
    {
        return 5;
    }
    SetVoicePage(0, 0);
    block.fill(0);
    render(block, 0);
    return block[0] == 0 && block[1] == 0 ? 0 : 6;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 7;
}
