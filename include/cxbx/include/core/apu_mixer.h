#pragma once

#include "apu_voice.h"
#include "xbox_adpcm_decoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace cxbx::audio
{
// The VP input address space consists of 4 KiB scatter/gather entries.
// Do not assume adjacent virtual pages map to adjacent physical memory.
using VoicePages = std::array<std::uint32_t, 4096>;

template<class Copy>
bool ReadVoiceBytes(const VoicePages& pages, std::uint32_t address,
                    std::span<std::uint8_t> bytes, Copy copy)
{
    while(!bytes.empty())
    {
        const auto page = address >> 12;
        if(page >= pages.size() || !pages[page] || (pages[page] & 4095u))
            return false;
        const auto offset = address & 4095u;
        const auto size = (std::min)(bytes.size(), std::size_t(4096 - offset));
        if(!copy(pages[page] + offset, bytes.first(size)))
            return false;
        address += static_cast<std::uint32_t>(size);
        bytes = bytes.subspan(size);
    }
    return true;
}

struct VoiceBuffer
{
    std::uint32_t format, base, loop, end, bins, volume;
    std::int16_t pitch;
};

inline float VoiceGain(unsigned volume)
{
    // VP attenuation is in 1/64 dB. All bits set means silence.
    return volume == 4095 ? 0.0f : std::pow(10.0f, -static_cast<float>(volume) / 1280.0f);
}

struct StereoSample
{
    float left, right;
};

// Mix the first two sends of buffer voices directly into a 48 kHz host
// stream. There is no GP DSP routing or envelope processing in this path.
template <class Read>
std::size_t MixVoiceFrames(const VoiceBuffer& voice, double& cursor, std::span<StereoSample> output, Read read)
{
    const unsigned container = voice.format >> 30;
    const unsigned channels = (voice.format & (1u << 27)) ? 2 : 1;
    const bool adpcm = container == 2;
    if((voice.format & (VoiceStream | VoiceMultipass)) || voice.end > 0xffffff ||
       voice.base > 0xffffff || voice.loop > voice.end ||
       (!adpcm && (container != 1 || ((voice.format >> 28) & 3) != 1)) ||
       ((voice.format >> 16) & 31) + 1 != channels)
        return 0;

    const double step = std::exp2(voice.pitch / 4096.0);
    float left = VoiceGain((voice.volume >> 4) & 4095);
    float right = VoiceGain(voice.volume >> 20);
    // CFG_VBIN packs V0BIN and V1BIN in the low two five-bit fields.
    // Keep each send's attenuation with its source when FL/FR are reversed.
    const bool swapped = (voice.bins & 0x3ffu) == 1;
    if(channels == 1 && (voice.bins & 31) == 2)
    {
        left = right = left * 0.70710678f; // Center send.
    }
    std::array<std::int16_t, 128> samples{};
    unsigned cached = ~0u;
    const auto sample = [&](unsigned frame, StereoSample& value)
    {
        const unsigned block = frame / 64;
        if(block != cached)
        {
            auto* pcm = reinterpret_cast<std::uint8_t*>(samples.data());
            if(adpcm)
            {
                std::array<std::uint8_t, 72> encoded;
                const unsigned count = 36 * channels;
                if(!read(voice.base + block * count, std::span(encoded).first(count)) ||
                   !DecodeXboxAdpcm(encoded.data(), count, channels, pcm, sizeof(samples)))
                    return false;
            }
            else
            {
                const auto frames = (std::min)(64u, voice.end + 1 - block * 64);
                if(!read(voice.base + block * 128 * channels,
                         std::span(pcm, frames * channels * 2)))
                    return false;
            }
            cached = block;
        }
        const unsigned i = (frame % 64) * channels;
        value = { static_cast<float>(samples[i]), static_cast<float>(samples[i + channels - 1]) };
        return true;
    };
    std::size_t produced = 0;
    for(auto& out : output)
    {
        if(cursor >= voice.end + 1.0)
        {
            if(!(voice.format & VoiceLoop))
                break;
            cursor = voice.loop + std::fmod(cursor - voice.loop, voice.end + 1.0 - voice.loop);
        }
        const unsigned frame = static_cast<unsigned>(cursor);
        StereoSample current;
        if(!sample(frame, current))
            break;
        // Interpolate across compressed block boundaries and the loop seam.
        const auto fraction = static_cast<float>(cursor - frame);
        if(fraction && (frame < voice.end || (voice.format & VoiceLoop)))
        {
            StereoSample next;
            if(!sample(frame == voice.end ? voice.loop : frame + 1, next))
                break;
            current.left += fraction * (next.left - current.left);
            current.right += fraction * (next.right - current.right);
        }
        const auto first = current.left * left;
        const auto second = current.right * right;
        out.left += swapped ? second : first;
        out.right += swapped ? first : second;
        cursor += step;
        ++produced;
    }
    return produced;
}

template <class Read>
bool MixVoice(const VoiceBuffer& voice, double& cursor, std::span<StereoSample> output, Read read)
{
    return MixVoiceFrames(voice, cursor, output, read) == output.size();
}
} // namespace cxbx::audio
