// SPDX-License-Identifier: MIT
// Exercise the real APU command and mixing paths with an in-memory output
// sink and synthetic guest memory.
#include "apu_output.h"
#include "core/audio_output.h"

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
constexpr unsigned compressed = 0x4000;
constexpr unsigned monoPage = 0x6000;
constexpr unsigned ringPage = 0x7000;
} // namespace

namespace cxbx::audio
{
bool HasAudioMixer() noexcept
{
    return render != nullptr;
}

bool StartAudioOutput(OutputSource voices, OutputSource apu) noexcept
{
    render = apu;
    return voices && apu;
}
} // namespace cxbx::audio

extern "C" bool EmuCopyLockedAudioBytes(std::uint32_t physical, void* dest, std::uint32_t bytes)
{
    if(physical >= ringPage && physical < ringPage + 4096 && bytes <= ringPage + 4096 - physical)
    {
        std::memset(dest, 1, bytes);
        return true;
    }
    if(physical == monoPage && bytes == 30 * sizeof(std::int16_t))
    {
        std::memset(dest, 1, bytes);
        return true;
    }
    if(physical == compressed && bytes == 72)
    {
        // Two constant channels, with independent ADPCM predictors.
        std::array<std::uint8_t, 72> encoded{ 0, 0x40, 0, 0, 0, 0xc0 };
        std::memcpy(dest, encoded.data(), bytes);
        return true;
    }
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
    if(block[0] != 0.375f || block[1] != -0.25f || block[2] != 0.125f || block.back() != -0.125f ||
       LoopBufferPosition(0) != 1)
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
    if(block[0] != 0 || block[1] != 0 || LoopBufferPosition(0))
    {
        return 6;
    }

    // Two PCM segments and a second bank must play without a block of
    // silence between them. The stream address is physical, independent
    // of the now unmapped voice page.
    constexpr VoiceBuffer stream{ 0x5981e0e6, 0, 0, 0, 0x20, 0, 0 };
    for(unsigned i = 64; i < 67; ++i)
    {
        SetStreamDescriptor(i, false, page);
        SetStreamDescriptor(i, true, 0x00850002);
    }
    SetStreamList(120, 0, (64u << 8u) | 2u);
    PlayBuffer(120, stream);
    SetStreamList(120, 1, (66u << 8u) | 1u);
    PauseBuffer(120, true);
    render(block, 0);
    unsigned index, bank;
    if(block[0] != 0.0f || TakeStreamCompletion(index, bank))
    {
        return 8;
    }
    PauseBuffer(120, false);
    render(block, 0);
    for(unsigned i = 0; i < 12; ++i)
    {
        if(block[i] != static_cast<float>(samples[i % 4]) / 65536.0f)
        {
            return 9;
        }
    }
    if(block[12] != 0.0f || !TakeStreamCompletion(index, bank) || index != 120 || bank != 0 ||
       !TakeStreamCompletion(index, bank) || index != 120 || bank != 1 || TakeStreamCompletion(index, bank))
    {
        return 10;
    }
    block.fill(0);
    render(block, 0);
    if(block[0] != 0.0f || TakeStreamCompletion(index, bank))
    {
        return 11;
    }
    SetStreamList(120, 0, (64u << 8u) | 1u);
    render(block, 0);
    StopBuffer(120);
    if(block[0] != 0.25f || block[4] != 0.0f || TakeStreamCompletion(index, bank))
    {
        return 12;
    }

    // Four 64-frame ADPCM segments at 24 kHz span two 480-frame blocks.
    constexpr VoiceBuffer adpcm{ 0xa981e0e6, 0, 0, 0, 0x20, 0, -4096 };
    for(unsigned i = 0; i < 4; ++i)
    {
        SetStreamDescriptor(i, false, compressed);
        SetStreamDescriptor(i, true, 0x00860040);
    }
    PlayBuffer(117, adpcm);
    SetStreamList(117, 0, 0xffffff04);
    block.fill(0);
    render(block, 0);
    if(block[0] != 0.0f || TakeStreamCompletion(index, bank))
    {
        return 13;
    }
    SetStreamList(117, 0, 4);
    render(block, 0);
    if(block[0] != 0.25f || block.back() != -0.25f || TakeStreamCompletion(index, bank))
    {
        return 14;
    }
    block.fill(0);
    render(block, 0);
    if(block[63] != -0.25f || block[64] != 0.0f || !TakeStreamCompletion(index, bank) ||
       index != 117 || bank || TakeStreamCompletion(index, bank))
    {
        return 15;
    }
    // A failed physical read cannot advance or signal the list. Replacing
    // the bank with a readable segment should restart at its first frame.
    SetStreamDescriptor(0, false, 0x5000);
    SetStreamList(117, 1, 1);
    block.fill(0);
    render(block, 0);
    if(block[0] != 0.0f || TakeStreamCompletion(index, bank))
    {
        return 16;
    }
    SetStreamList(117, 1, (1u << 8u) | 1u);
    render(block, 0);
    if(block[0] != 0.25f || block[255] != -0.25f || block[256] != 0.0f ||
       !TakeStreamCompletion(index, bank) || index != 117 || bank != 1)
    {
        return 17;
    }
    // A one-shot frees its slot without a guest cursor poll. Neither
    // the earlier loops nor the stream banks may report a buffer end.
    if(TakeBufferCompletion(index))
    {
        return 18;
    }
    SetVoicePage(0, page);
    constexpr VoiceBuffer effect{ 0x5801e0e6, 0, 0, 1, 0x20, 0, 0 };
    for(unsigned i = 0; i < 64; ++i)
    {
        PlayBuffer(68, effect);
        block.fill(0);
        render(block, 0);
        if(block[0] != 0.25f || !TakeBufferCompletion(index) || index != 68 || TakeBufferCompletion(index))
        {
            return 19;
        }
    }

    // A stopped or replayed generation must not retire its successor.
    PlayBuffer(68, effect);
    PlayBuffer(69, effect);
    render(block, 0);
    StopBuffer(68);
    PlayBuffer(69, effect);
    PauseBuffer(69, true);
    render(block, 0);
    if(TakeBufferCompletion(index))
    {
        return 20;
    }
    PauseBuffer(69, false);
    auto persistent = effect;
    persistent.format |= VoicePersist;
    PlayBuffer(70, persistent);
    render(block, 0);
    if(!TakeBufferCompletion(index) || index != 69 || TakeBufferCompletion(index))
    {
        return 21;
    }
    SetVoicePage(0, 0);
    PlayBuffer(68, effect);
    render(block, 0);
    if(TakeBufferCompletion(index))
    {
        return 22;
    }

    // At 1/16 speed these 30 mono samples fill exactly one 480-frame
    // output block. Both completions must already be ready to drain.
    SetVoicePage(0, monoPage);
    constexpr VoiceBuffer mono{ 0x5000e0e6, 0, 0, 29, 0x20, 0, -16384 };
    PlayBuffer(68, mono);
    PlayBuffer(69, mono);
    block.fill(0);
    render(block, 0);
    unsigned other = 0;
    if(block.back() == 0 || !TakeBufferCompletion(index) || !TakeBufferCompletion(other) ||
       (std::min)(index, other) != 68 || (std::max)(index, other) != 69 || TakeBufferCompletion(index))
    {
        return 23;
    }
    // A movie refills the circular PCM buffer behind the mixer. Polling
    // and pausing cannot release frames that have not been mixed yet.
    constexpr VoiceBuffer ring{ 0x5a01e0a4, 0, 0, 16383, 0x20, 0, 0 };
    for(unsigned i = 0; i < 16; ++i)
    {
        SetVoicePage(i, ringPage);
    }
    PlayBuffer(70, ring);
    for(unsigned i = 0; i < 36; ++i)
    {
        if(LoopBufferPosition(70) != (i * BlockFrames) % (ring.end + 1))
        {
            return 24;
        }
        render(block, 0);
    }
    PauseBuffer(70, true);
    render(block, 0);
    if(LoopBufferPosition(70) != 896)
    {
        return 25;
    }
    PlayBuffer(70, ring);
    if(LoopBufferPosition(70) != 0)
    {
        return 26;
    }
    StopBuffer(70);
    if(LoopBufferPosition(70) || LoopBufferPosition(256))
    {
        return 27;
    }
    return 0;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 7;
}
