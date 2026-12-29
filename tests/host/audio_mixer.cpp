#include "core/audio_mixer.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace
{
using namespace cxbx::audio;
void Check(bool ok, const char* message)
{
    if(!ok)
    {
        throw std::runtime_error(message);
    }
}

void TestResampling()
{
    // Compare each frame to an independent scalar interpolation. The span
    // starts one byte into storage to exercise unaligned signed PCM.
    constexpr unsigned frames = 19;
    constexpr unsigned first = 5;
    constexpr auto length = std::uint64_t{ frames } * OutputRate;
    constexpr auto start = std::uint64_t{ first } * OutputRate;
    for(unsigned channels : { 1u, 2u })
    {
        for(unsigned bits : { 8u, 16u, 24u, 32u })
        {
            std::array<std::uint8_t, 1 + frames * 2 * 4> storage{};
            auto pcm = std::span(storage).subspan(1, frames * channels * bits / 8);
            const auto sample = [channels](unsigned i, unsigned channel)
            {
                return static_cast<int>((i * 97 + (channel % channels) * 41) % 256) - 128;
            };
            for(unsigned i = 0; i < frames * channels; ++i)
            {
                const int value = sample(i / channels, i % channels) + (bits == 8 ? 128 : 0);
                pcm[(i + 1) * (bits / 8) - 1] = static_cast<std::uint8_t>(value);
            }
            for(unsigned rate : { 8000u, 44100u, 48000u, 96001u })
            {
                PcmVoice voice{ channels, bits, rate };
                std::uint64_t phase = 0;
                for(int pass = 0; pass < 2; ++pass)
                {
                    MixBlock block{};
                    voice.Mix(pcm, true, block, first);
                    for(unsigned i = 0; i < BlockFrames; ++i)
                    {
                        if(phase >= length)
                        {
                            phase = start + (phase - length) % (length - start);
                        }
                        const auto index = static_cast<unsigned>(phase / OutputRate);
                        const unsigned next = index + 1 == frames ? first : index + 1;
                        const float fraction = static_cast<float>(phase % OutputRate) / OutputRate;
                        for(unsigned ch = 0; ch < 2; ++ch)
                        {
                            const float a = static_cast<float>(sample(index, ch)) / 128.f;
                            const float b = static_cast<float>(sample(next, ch)) / 128.f;
                            Check(std::abs(block[2 * i + ch] - (a + fraction * (b - a))) < 0.000001f, "resampled PCM");
                        }
                        phase += rate;
                    }
                    Check(voice.phase == phase, "exact phase after loop seams");
                }
            }
        }
    }
}

void TestVoice()
{
    MixBlock block{};
    PcmVoice voice{ 1, 8, 24000 };
    constexpr std::uint8_t mono[] = { 128, 192 };
    voice.Mix(mono, true, block);
    Check(block[0] == 0 && block[2] == 0.25f && block[5] == 0.5f && block[6] == 0.25f,
          "unsigned 8-bit PCM and interpolation across loop");
    voice = { 2, 16, 48000 };
    constexpr std::uint8_t stereo[] = { 0, 0x80, 0, 0x40 };
    voice.SetGain(-2000, 10000);
    voice.Mix(stereo, false, block);
    Check(block[0] == 0 && std::abs(block[1] - 0.05f) < 0.00001f && block[3] == 0.25f,
          "additive stereo gain and full right pan");
    block.fill(0);
    voice.Mix(stereo, false, block);
    Check(block[1] == 0, "finished one-shot stays silent");
    voice.phase = 0;
    voice.SetLevels({ -10000, -10000, 0, 0 });
    voice.Mix(stereo, false, block);
    Check(block[0] == 0.5f && block[1] == -1, "crossed stereo sends");
    voice.phase = 0;
    voice.SetLevels({ 0, -10000, -10000, 0 });
    block.fill(0);
    voice.Mix(stereo, false, block);
    Check(block[0] == -0.5f && block[1] == 0, "two channels feeding the same speaker");
    block.fill(0);
    voice = { 1, 16, 44100 };
    const std::array<std::uint8_t, 2000> samples{};
    voice.Mix(samples, true, block);
    voice.Mix(samples, true, block);
    Check(voice.phase == 882ull * OutputRate, "fractional resampling preserves phase");
    voice = { 4, 16, 48000 };
    constexpr std::uint8_t quad[] = { 0, 0, 0, 0, 0, 0x40, 0, 0xC0 };
    voice.Mix(quad, false, block);
    Check(block[0] > 0.35f && block[1] < -0.35f, "surround downmix");
    Check(!PcmVoice{ 0, 16, 48000 }.Valid() && !PcmVoice{ 1, 12, 48000 }.Valid(),
          "invalid sample geometry");
}
} // namespace

int main()
{
    try
    {
        TestVoice();
        TestResampling();
        return 0;
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
