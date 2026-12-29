#include "core/audio_mixer.h"
#include "core/pcm_converter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cxbx::audio
{
bool PcmVoice::Valid() const noexcept
{
    return frequency != 0 && channels != 0 &&
           ((channels <= 2 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) ||
            (bits == 16 && CanDownmixPcm16ToStereo(channels)));
}

void PcmVoice::SetGain(int volume, int pan) noexcept
{
    SetLevels({ volume - std::max(pan, 0), volume + std::min(pan, 0) });
}

void PcmVoice::SetLevels(StereoLevels levels) noexcept
{
    const auto gain = [](int level)
    {
        return level <= -10000 ? 0.0f : std::pow(10.0f, static_cast<float>(level) / 2000.0f);
    };
    left = gain(levels.left);
    right = gain(levels.right);
    leftToRight = gain(levels.leftToRight);
    rightToLeft = gain(levels.rightToLeft);
}

namespace
{
float Sample(const std::uint8_t* src, unsigned bytes) noexcept
{
    if(bytes == 1)
    {
        return (static_cast<float>(*src) - 128.0f) / 128.0f;
    }
    // Little-endian signed PCM, potentially unaligned.
    if(bytes == 2)
    {
        std::int16_t sample;
        std::memcpy(&sample, src, sizeof(sample));
        return static_cast<float>(sample) / 32768.0f;
    }
    std::int32_t value = 0;
    std::memcpy(reinterpret_cast<std::uint8_t*>(&value) + sizeof(value) - bytes, src, bytes);
    return static_cast<float>(value) / 2147483648.0f;
}

struct Frame
{
    float left;
    float right;
};

Frame Decode(const std::uint8_t* src, unsigned channels, unsigned bytes) noexcept
{
    std::uint8_t stereo[4];
    if(channels > 2)
    {
        DownmixPcm16ToStereo(src, 1, channels, stereo);
        src = stereo;
    }
    const float left = Sample(src, bytes);
    return { left, channels == 1 ? left : Sample(src + bytes, bytes) };
}
} // namespace

void PcmVoice::Mix(std::span<const std::uint8_t> pcm, bool looping, MixBlock& output,
                   std::uint32_t loopStartFrame) noexcept
{
    if(!Valid())
    {
        return;
    }
    const unsigned bytes = bits / 8;
    const unsigned stride = channels * bytes;
    const auto frames = pcm.size() / stride;
    if(!frames || (looping && loopStartFrame >= frames))
    {
        return;
    }
    // Divide once per block on i686. Carry the fractional frame separately
    // and reuse the interpolator's next frame on the following iteration.
    auto index = phase / OutputRate;
    auto remainder = static_cast<unsigned>(phase % OutputRate);
    const auto wholeStep = frequency / OutputRate;
    const auto fractionStep = frequency % OutputRate;
    auto cached = static_cast<std::uint64_t>(frames);
    Frame neighbor{};
    for(unsigned i = 0; i < BlockFrames; ++i)
    {
        if(index >= frames)
        {
            if(!looping)
            {
                break;
            }
            index = loopStartFrame + (index - frames) % (frames - loopStartFrame);
        }
        auto value = index == cached ? neighbor : Decode(pcm.data() + index * stride, channels, bytes);
        if(remainder)
        {
            const auto next = index + 1 < frames ? index + 1 : (looping ? loopStartFrame : index);
            if(cached != next)
            {
                cached = next;
                neighbor = Decode(pcm.data() + next * stride, channels, bytes);
            }
            const float fraction = static_cast<float>(remainder) / OutputRate;
            value.left += fraction * (neighbor.left - value.left);
            value.right += fraction * (neighbor.right - value.right);
        }
        output[2 * i] += value.left * left + value.right * rightToLeft;
        output[2 * i + 1] += value.right * right + value.left * leftToRight;
        remainder += fractionStep;
        index += wholeStep;
        if(remainder >= OutputRate)
        {
            ++index;
            remainder -= OutputRate;
        }
    }
    phase = index * OutputRate + remainder;
}
} // namespace cxbx::audio
