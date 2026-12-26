#include "core/audio_mixer.h"

#include <algorithm>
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

void TestQueue()
{
    AudioQueue queue;
    MixBlock a;
    MixBlock b;
    MixBlock out;
    a.fill(1);
    b.fill(2);
    Check(queue.Push(a) && queue.Push(b) && !queue.Push(a), "bounded queue");
    Check(queue.Read(out.data(), 3) == 3 && queue.Full(), "partial read retains block");
    Check(queue.Read(out.data(), BlockFrames) == BlockFrames && out[953] == 1 && out[954] == 2,
          "callback straddles two blocks");
    Check(queue.Push(a), "released block can be reused");
    Check(queue.Read(out.data(), BlockFrames) == BlockFrames && out[953] == 2 && out[954] == 1,
          "wraparound");
    Check(queue.Read(out.data(), BlockFrames) == BlockFrames - 3 && out[953] == 1 &&
              std::all_of(out.begin() + 954, out.end(), [](float v)
                          { return v == 0; }),
          "underrun fills both channels with silence");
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
        TestQueue();
        TestVoice();
        return 0;
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
