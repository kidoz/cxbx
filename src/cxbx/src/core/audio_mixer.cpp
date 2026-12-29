#include "core/audio_mixer.h"
#include "core/pcm_converter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cxbx::audio
{
bool AudioQueue::Full() const noexcept
{
    return written.load(std::memory_order_relaxed) - read.load(std::memory_order_acquire) == blocks.size();
}

bool AudioQueue::Push(const MixBlock& block) noexcept
{
    if(Full())
    {
        return false;
    }
    const auto index = written.load(std::memory_order_relaxed);
    blocks[index % blocks.size()] = block;
    written.store(index + 1, std::memory_order_release);
    return true;
}

unsigned AudioQueue::Read(float* output, unsigned frames) noexcept
{
    unsigned copied = 0;
    auto index = read.load(std::memory_order_relaxed);
    while(copied < frames && index != written.load(std::memory_order_acquire))
    {
        const auto count = std::min(frames - copied, BlockFrames - offset);
        std::copy_n(blocks[index % blocks.size()].data() + offset * 2, count * 2, output + copied * 2);
        offset += count;
        copied += count;
        if(offset == BlockFrames)
        {
            offset = 0;
            read.store(++index, std::memory_order_release);
        }
    }
    std::fill(output + copied * 2, output + frames * 2, 0.0f);
    return copied;
}

bool PcmVoice::Valid() const noexcept
{
    return frequency != 0 && channels != 0 &&
           ((channels <= 2 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) ||
            (bits == 16 && CanDownmixPcm16ToStereo(channels)));
}

void PcmVoice::SetGain(int volume, int pan) noexcept
{
    const auto gain = [](int level)
    {
        return level <= -10000 ? 0.0f : std::pow(10.0f, static_cast<float>(level) / 2000.0f);
    };
    left = gain(volume - std::max(pan, 0));
    right = gain(volume + std::min(pan, 0));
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
    const std::uint64_t length = static_cast<std::uint64_t>(frames) * OutputRate;
    if(!length || (looping && loopStartFrame >= frames))
    {
        return;
    }
    for(unsigned i = 0; i < BlockFrames; ++i)
    {
        if(phase >= length)
        {
            if(!looping)
            {
                return;
            }
            const auto start = static_cast<std::uint64_t>(loopStartFrame) * OutputRate;
            phase = start + (phase - length) % (length - start);
        }
        const auto index = static_cast<std::size_t>(phase / OutputRate);
        const auto next = index + 1 < frames ? index + 1 : (looping ? loopStartFrame : index);
        const float fraction = static_cast<float>(phase % OutputRate) / OutputRate;
        const auto a = Decode(pcm.data() + index * stride, channels, bytes);
        const auto b = Decode(pcm.data() + next * stride, channels, bytes);
        output[2 * i] += (a.left + fraction * (b.left - a.left)) * left;
        output[2 * i + 1] += (a.right + fraction * (b.right - a.right)) * right;
        phase += frequency;
    }
}
} // namespace cxbx::audio
