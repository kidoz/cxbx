#include "core/dsound_voice_model.h"

#include <algorithm>
#include <cmath>

namespace cxbx::audio
{
namespace
{
// The sides of a stereo output a mixbin reaches. The I3DL2 mixbin and the
// effect sends feed effects the emulator does not run: a voice played there
// alone is not heard.
enum class MixBinSide : std::uint8_t
{
    None,
    Left,
    Right,
    Both
};

constexpr MixBinSide SideOfMixBin(std::uint32_t mixBin) noexcept
{
    switch(mixBin)
    {
        case MixBinFrontLeft:
        case MixBinBackLeft:
        case MixBinXtalkFrontLeft:
        case MixBinXtalkBackLeft:
            return MixBinSide::Left;

        case MixBinFrontRight:
        case MixBinBackRight:
        case MixBinXtalkFrontRight:
        case MixBinXtalkBackRight:
            return MixBinSide::Right;

        case MixBinFrontCenter:
        case MixBinLowFrequency:
            return MixBinSide::Both;

        default:
            return MixBinSide::None;
    }
}

// _DirectSoundDefaultMixBinVolumePairs_* of dsound.lib (identical 5558-5933),
// one table per channel count and the 3D one.
constexpr MixBinVolumePair kStereoMixBins[2] = {
    { MixBinFrontLeft, 0 },
    { MixBinFrontRight, 0 }
};
constexpr MixBinVolumePair kFourChannelMixBins[4] = {
    { MixBinFrontLeft, 0 },
    { MixBinFrontRight, 0 },
    { MixBinBackLeft, 0 },
    { MixBinBackRight, 0 }
};
constexpr MixBinVolumePair kSixChannelMixBins[6] = {
    { MixBinFrontLeft, 0 },
    { MixBinFrontRight, 0 },
    { MixBinFrontCenter, 0 },
    { MixBinLowFrequency, 0 },
    { MixBinBackLeft, 0 },
    { MixBinBackRight, 0 }
};
constexpr MixBinVolumePair kThreeDMixBins[5] = {
    { MixBinXtalkFrontLeft, 0 },
    { MixBinXtalkBackLeft, 0 },
    { MixBinXtalkFrontRight, 0 },
    { MixBinXtalkBackRight, 0 },
    { MixBinI3DL2, 0 }
};

std::int32_t VolumeOnMixBin(const VoiceSettings& voice, std::uint32_t mixBin) noexcept
{
    return mixBin < kMixBinCount ? voice.mixBinVolume[mixBin] : 0;
}

[[nodiscard]] constexpr std::int32_t ClampVolume(std::int64_t volume) noexcept
{
    return volume < kVolumeMin
               ? kVolumeMin
               : (volume > kVolumeMax ? kVolumeMax : static_cast<std::int32_t>(volume));
}

// CDirectSoundVoiceSettings::IncludeSubMixBin: puts the mixbin on the voice
// once per channel, fewer times when the voice already carries it, and never
// past the eight a voice holds.
void IncludeSubMixBin(VoiceSettings& voice, std::uint32_t mixBin) noexcept
{
    std::uint32_t existing = 0;
    for(std::uint32_t i = 0; i < voice.mixBinCount; ++i)
    {
        existing += voice.mixBins[i] == mixBin ? 1 : 0;
    }

    if(existing >= voice.channels)
    {
        return;
    }

    std::uint32_t add = std::min(voice.channels - existing, kVoiceMixBinCapacity);
    if(voice.mixBinCount + add > kVoiceMixBinCapacity)
    {
        voice.mixBinCount = kVoiceMixBinCapacity - add;
    }

    while(add-- != 0)
    {
        voice.mixBins[voice.mixBinCount++] = static_cast<std::uint8_t>(mixBin);
    }
}

void RemoveMixBin(VoiceSettings& voice, std::uint32_t mixBin) noexcept
{
    std::uint32_t kept = 0;
    for(std::uint32_t i = 0; i < voice.mixBinCount; ++i)
    {
        if(voice.mixBins[i] != mixBin)
        {
            voice.mixBins[kept++] = voice.mixBins[i];
        }
    }

    voice.mixBinCount = kept;
}

// The least attenuation, toward `toward`, of the pair the voice has on
// `mixBin`: straight to the speaker the mixbin feeds, or through the mix-in
// buffer the voice plays into when the mixbin is its input.
std::int32_t PairAttenuation(const VoiceSettings& voice, std::uint32_t mixBin,
                             MixBinSide toward) noexcept
{
    if(voice.output != nullptr && mixBin == voice.output->inputMixBin &&
       IsMixInDestination(*voice.output))
    {
        const VoiceSettings& output = *voice.output;
        std::int64_t result = kVolumeMin;
        const std::uint32_t outputCount =
            output.mixBinCount < kVoiceMixBinCapacity ? output.mixBinCount
                                                      : kVoiceMixBinCapacity;
        for(std::uint32_t i = 0; i < outputCount; ++i)
        {
            const std::uint32_t outputMixBin = output.mixBins[i];
            const MixBinSide side = SideOfMixBin(outputMixBin);
            if(outputMixBin < kMixBinCount && (side == MixBinSide::Both || side == toward))
            {
                const std::int64_t attenuation =
                    static_cast<std::int64_t>(VolumeOnMixBin(voice, mixBin)) +
                    VolumeOnMixBin(output, outputMixBin) + output.volume -
                    output.headroom;
                result = std::max(result, attenuation);
            }
        }

        return ClampVolume(result);
    }

    const MixBinSide side = SideOfMixBin(mixBin);
    if(mixBin < kMixBinCount && (side == MixBinSide::Both || side == toward))
    {
        return ClampVolume(voice.mixBinVolume[mixBin]);
    }

    return kVolumeMin;
}
} // namespace

std::int32_t CalculatePitch(std::uint32_t frequency) noexcept
{
    if(frequency == 0)
    {
        return kPitchMin;
    }

    const float ratio = static_cast<float>(frequency) * (1.0f / 48000.0f);
    return static_cast<std::int32_t>(
        std::nearbyint(4096.0 * std::log2(static_cast<double>(ratio))));
}

std::int32_t AmplitudeToVolume(float amplitude) noexcept
{
    if(!(amplitude > 0.0f))
    {
        return kVolumeMin;
    }

    if(amplitude >= 1.0f)
    {
        return kVolumeMax;
    }

    const float volume = 2000.0f * std::log10(static_cast<double>(amplitude));
    return static_cast<std::int32_t>(volume);
}

void SetMixBins(VoiceSettings& voice, const MixBinVolumePair* pairs,
                std::uint32_t count) noexcept
{
    if(pairs == nullptr)
    {
        if((voice.flags & (VoiceCtrl3D | VoiceInternal3D)) != 0)
        {
            pairs = kThreeDMixBins;
            count = 5;
        }
        else if(voice.output != nullptr)
        {
            count = 0;
        }
        else if(voice.channels >= 5)
        {
            pairs = kSixChannelMixBins;
            count = 6;
        }
        else if(voice.channels >= 3)
        {
            pairs = kFourChannelMixBins;
            count = 4;
        }
        else
        {
            pairs = kStereoMixBins;
            count = 2;
        }
    }

    count = std::min(count, kVoiceMixBinCapacity);
    for(std::uint32_t i = 0; i < count; ++i)
    {
        const std::uint32_t mixBin = pairs[i].mixBin;
        voice.mixBins[i] = static_cast<std::uint8_t>(mixBin);
        if(mixBin < kMixBinCount)
        {
            voice.mixBinVolume[mixBin] = pairs[i].volume;
        }
    }

    voice.mixBinCount = count;
    if(voice.output != nullptr && IsMixInDestination(*voice.output))
    {
        IncludeSubMixBin(voice, voice.output->inputMixBin);
    }
}

void SetMixBinVolumes(VoiceSettings& voice, const MixBinVolumePair* pairs,
                      std::uint32_t count) noexcept
{
    if(pairs == nullptr)
    {
        return;
    }

    for(std::uint32_t i = 0; i < count; ++i)
    {
        if(pairs[i].mixBin < kMixBinCount)
        {
            voice.mixBinVolume[pairs[i].mixBin] = pairs[i].volume;
        }
    }
}

void SetOutputBuffer(VoiceSettings& voice, const VoiceSettings* output) noexcept
{
    if(voice.output != nullptr && IsMixInDestination(*voice.output))
    {
        RemoveMixBin(voice, voice.output->inputMixBin);
    }

    voice.output = output;
    if(output == nullptr || !IsMixInDestination(*output))
    {
        return;
    }

    voice.mixBinCount = 0;
    IncludeSubMixBin(voice, output->inputMixBin);

    // The voice's channels share its power: a channel is mixed at a fraction
    // of it. A voice without channels takes no copy and keeps no volume.
    if(voice.channels != 0 && output->inputMixBin < kMixBinCount)
    {
        voice.mixBinVolume[output->inputMixBin] =
            AmplitudeToVolume(1.0f / static_cast<float>(voice.channels));
    }
}

VoiceProperties ReadVoiceProperties(const VoiceSettings& voice) noexcept
{
    VoiceProperties properties;
    const std::uint32_t count =
        voice.mixBinCount < kVoiceMixBinCapacity ? voice.mixBinCount
                                                 : kVoiceMixBinCapacity;
    for(std::uint32_t i = 0; i < kVoiceMixBinCapacity; ++i)
    {
        if(i >= count)
        {
            properties.mixBinVolumePairs[i] = { 0xFFFFFFFFu, kVolumeMin };
            continue;
        }

        const std::uint32_t mixBin = voice.mixBins[i];
        const std::int64_t total =
            static_cast<std::int64_t>(VolumeOnMixBin(voice, mixBin)) + voice.volume -
            voice.headroom;
        properties.mixBinVolumePairs[i] = { mixBin, ClampVolume(total) };
    }

    properties.mixBinCount = count;
    properties.pitch = EffectivePitch(voice);
    return properties;
}

void HostVoiceVolume(const VoiceSettings& voice, std::uint32_t hostChannels,
                     std::int32_t& volume, std::int32_t& pan) noexcept
{
    const std::uint32_t mixBinCount =
        voice.mixBinCount < kVoiceMixBinCapacity ? voice.mixBinCount
                                                 : kVoiceMixBinCapacity;
    const std::uint32_t pairsPerChannel =
        voice.channels != 0 ? mixBinCount / voice.channels : 0;

    // The least attenuation of the pairs of one voice channel that reach
    // `toward`.
    auto attenuation = [&](std::uint32_t channel, MixBinSide toward) -> std::int32_t
    {
        if(pairsPerChannel == 0 || channel >= voice.channels)
        {
            return kVolumeMin;
        }

        std::int32_t result = kVolumeMin;
        const std::uint32_t first = channel * pairsPerChannel;
        const std::uint32_t last = std::min(first + pairsPerChannel, mixBinCount);
        for(std::uint32_t i = first; i < last; ++i)
        {
            result = std::max(result, PairAttenuation(voice, voice.mixBins[i], toward));
        }

        return result;
    };

    std::int32_t left = kVolumeMin;
    std::int32_t right = kVolumeMin;
    if(pairsPerChannel != 0)
    {
        for(std::uint32_t channel = 0; channel < voice.channels; ++channel)
        {
            left = std::max(left, attenuation(channel, MixBinSide::Left));
            right = std::max(right, attenuation(channel, MixBinSide::Right));
        }
    }

    if(hostChannels > 2)
    {
        left = right = std::max(left, right);
    }

    const std::int64_t total = static_cast<std::int64_t>(voice.volume) -
                               voice.headroom + std::max(left, right);
    volume = ClampVolume(total);
    const std::int64_t balance = static_cast<std::int64_t>(right) - left;
    pan = balance < -10000 ? -10000
                           : (balance > 10000 ? 10000 : static_cast<std::int32_t>(balance));
}
} // namespace cxbx::audio
