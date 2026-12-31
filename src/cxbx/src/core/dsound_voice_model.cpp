#include "core/dsound_voice_model.h"

#include <algorithm>
#include <cmath>
#include <numbers>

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

std::int32_t SpatialAttenuation(const VoiceSettings& voice) noexcept
{
    if(!voice.useSpatial)
    {
        return 0;
    }
    const auto& data = voice.spatial;
    return ClampVolume(static_cast<std::int64_t>(data.distance) + data.cone + data.direct);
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
                    output.headroom + (HasSourceFrame(voice) ? 0 : SpatialAttenuation(output));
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

    const float volume = static_cast<float>(2000.0 * std::log10(static_cast<double>(amplitude)));
    return std::max(kVolumeMin, static_cast<std::int32_t>(volume));
}

namespace
{
constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

float Finite(float value) noexcept
{
    return std::isfinite(value) ? value : 0.0f;
}

float Dot(Vector3 a, Vector3 b) noexcept
{
    return Finite(a.x * b.x + a.y * b.y + a.z * b.z);
}

Vector3 Cross(Vector3 a, Vector3 b) noexcept
{
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

Vector3 Difference(Vector3 a, Vector3 b) noexcept
{
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}

Vector3 Unit(Vector3 v, Vector3 fallback = {}) noexcept
{
    const float length = std::sqrt(Dot(v, v));
    if(length == 0)
    {
        return fallback;
    }
    return { v.x / length, v.y / length, v.z / length };
}

std::int32_t DistanceVolume(const Listener3D& listener, const Source3D& source,
                            std::span<const float> curve) noexcept
{
    const float low = Finite(source.minimum);
    const float high = std::max(low, Finite(source.maximum));
    const float distance = Finite(source.distance);
    if(low <= 0 || distance <= low)
    {
        return 0;
    }
    if(distance >= high && (source.flags & 4u) != 0)
    {
        return kVolumeMin;
    }
    if(high == low)
    {
        return 0;
    }
    if(!curve.empty())
    {
        // The implicit first point is unity at minimum distance.
        const float t = (std::min(distance, high) - low) / (high - low);
        const double offset = static_cast<double>(t) * curve.size();
        const auto i = std::min(static_cast<std::size_t>(offset), curve.size() - 1);
        const float a = i == 0 ? 1.0f : Finite(curve[i - 1]);
        const float b = Finite(curve[i]);
        return AmplitudeToVolume(std::lerp(a, b, static_cast<float>(offset - i)));
    }
    const float scale = std::max(0.0f, Finite(listener.rolloffFactor * source.rolloffFactor));
    const double excess = static_cast<double>(std::min(distance, high)) / low - 1;
    return AmplitudeToVolume(static_cast<float>(1.0 / (1.0 + scale * excess)));
}

template <class T>
void Update(T& field, T value, std::uint32_t& changes, std::uint32_t mask) noexcept
{
    if(field != value)
    {
        field = value;
        changes |= mask;
    }
}
} // namespace

void Calculate3D(Listener3D& listener, Source3D* source) noexcept
{
    const Vector3 forward = Unit(listener.front, { 0, 0, 1 });
    auto right = Unit(Cross(listener.up, forward));
    if(right == Vector3{})
    {
        // A missing or parallel up vector must not turn forward into right.
        const Vector3 up = std::abs(forward.y) < 0.99f ? Vector3{ 0, 1, 0 } : Vector3{ 0, 0, 1 };
        right = Unit(Cross(up, forward));
    }
    Update(listener.right, right, listener.changes, 0x40);
    listener.valid |= 0x40u;
    if(source == nullptr || source->mode == 2)
    {
        return;
    }

    const bool relative = source->mode == 1;
    const Vector3 offset = relative ? source->position
                                    : Difference(source->position, listener.position);
    const Vector3 velocity = relative ? source->velocity
                                      : Difference(source->velocity, listener.velocity);
    const Vector3 direction = Unit(offset);
    const Vector3 local = relative ? direction
                                   : Vector3{ Dot(direction, right),
                                              Dot(direction, Cross(forward, right)),
                                              Dot(direction, forward) };
    const float horizontal = std::hypot(local.x, local.z);
    const float azimuth = horizontal > 0 ? std::atan2(local.x, local.z) * kDegrees : 0;
    const float elevation = std::atan2(local.y, horizontal) * kDegrees;
    const float distance = std::sqrt(Dot(offset, offset));
    const float theta = distance > 0
                            ? std::acos(std::clamp(-Dot(direction, Unit(source->cone)), -1.f, 1.f)) *
                                  kDegrees
                            : 0.f;

    Update(source->direction, direction, source->changes, 0x08000000);
    Update(source->distance, distance, source->changes, 0x10000000);
    Update(source->azimuth, azimuth, source->changes, 0x20000000);
    Update(source->elevation, elevation, source->changes, 0x20000000);
    Update(source->coneAngle, theta, source->changes, 0x40000000);
    Update(source->radialSpeed, Dot(velocity, direction), source->changes, 0x80000000);
    source->valid |= 0xf8000000;
}

void CalculateVoiceData(const Listener3D& listener, const Source3D& source,
                        std::span<const float> curve, VoiceData3D& data) noexcept
{
    const bool enabled = source.mode != 2;
    const float azimuth = enabled ? std::clamp(Finite(source.azimuth), -180.f, 180.f) : 0;
    const float elevation = enabled ? std::clamp(Finite(source.elevation), -90.f, 90.f) : 0;
    const auto insideAngle = static_cast<float>(source.insideAngle);
    const float span = static_cast<float>(source.outsideAngle) - insideAngle;
    const float delta = 2 * Finite(source.coneAngle) - insideAngle;
    const float blend = span > 0 ? std::clamp(delta / span, 0.f, 1.f) : (delta > 0 ? 1.f : 0.f);
    const auto cone = static_cast<std::int32_t>(blend * static_cast<float>(ClampVolume(source.outsideVolume)));

    const double speed = static_cast<double>(Finite(source.radialSpeed)) *
                         Finite(source.distanceFactor) * Finite(listener.distanceFactor) *
                         Finite(source.dopplerFactor) * Finite(listener.dopplerFactor);
    const double ratio = std::clamp(1.0 - speed / 342.0, 0.0, 2.0);
    const auto pitch = ratio <= 0 ? kPitchMin : std::max(kPitchMin, static_cast<std::int32_t>(std::round(4096.0 * std::log2(ratio))));

    // The guest can request separate front/rear and center sends. The
    // stereo host folds these back down and uses the angles for panning.
    const float forward = std::cos(azimuth / kDegrees) * std::cos(elevation / kDegrees);
    const float rear = enabled && (source.flags & 1u) != 0 ? (1.f - forward) * 0.5f : 0.f;
    const float center = enabled && (source.flags & 2u) != 0 ? std::max(0.f, forward) : 0.f;
    Update(data.distance, enabled ? DistanceVolume(listener, source, curve) : 0, data.changes, 1);
    Update(data.cone, enabled ? cone : 0, data.changes, 2);
    Update(data.front, AmplitudeToVolume(std::sqrt(1.f - rear)), data.changes, 4);
    Update(data.rear, AmplitudeToVolume(std::sqrt(rear)), data.changes, 4);
    Update(data.sides, AmplitudeToVolume(std::sqrt(1.f - center)), data.changes, 8);
    Update(data.center, AmplitudeToVolume(std::sqrt(center)), data.changes, 8);
    Update(data.doppler, enabled ? pitch : 0, data.changes, 0x20);
    Update(data.azimuth, azimuth, data.changes, 0x40);
    Update(data.elevation, elevation, data.changes, 0x40);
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

void SetMixBinMask(VoiceSettings& voice, std::uint32_t mask) noexcept
{
    if(!mask || (voice.flags & VoiceCtrl3D))
    {
        SetMixBins(voice, nullptr, 0);
        return;
    }
    MixBinVolumePair pairs[kVoiceMixBinCapacity]{};
    std::uint32_t count = 0;
    for(std::uint32_t bin = 0; bin < kMixBinCount && count < kVoiceMixBinCapacity; ++bin)
    {
        if(mask & (1u << bin))
        {
            pairs[count++] = { bin, 0 };
        }
    }
    SetMixBins(voice, pairs, count);
}

void SetMaskedVolumes(VoiceSettings& voice, std::uint32_t mask, std::span<const std::int32_t> volumes) noexcept
{
    std::size_t index = 0;
    for(std::uint32_t bin = 0; bin < kMixBinCount; ++bin)
    {
        if(mask & (1u << bin))
        {
            voice.mixBinVolume[bin] = index < volumes.size() ? volumes[index] : 0;
            ++index;
        }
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

Vector3 HostVoiceDirection(const VoiceSettings& voice, std::int32_t pan) noexcept
{
    const VoiceSettings* spatial = &voice;
    if(voice.output != nullptr && IsMixInDestination(*voice.output) &&
       (voice.output->flags & (VoiceInternal3D | VoiceCtrl3D)) != 0)
    {
        spatial = voice.output;
    }
    if(spatial->useSpatial && (spatial->flags & (VoiceInternal3D | VoiceCtrl3D)) != 0)
    {
        const float azimuth = Finite(spatial->spatial.azimuth) / kDegrees;
        const float elevation = Finite(spatial->spatial.elevation) / kDegrees;
        return { std::sin(azimuth) * std::cos(elevation), std::sin(elevation),
                 std::cos(azimuth) * std::cos(elevation) };
    }
    // A voice can start on ordinary mixbins before being routed to a 3D bus.
    if(pan == 0)
    {
        return { 0, 0, 1 };
    }
    const float power = std::pow(10.f, -std::abs(static_cast<float>(pan)) / 1000.f);
    const float x = std::copysign((1 - power) / (1 + power), static_cast<float>(pan));
    return { x, 0, std::sqrt(1 - x * x) };
}

// Fallback for devices with only a stereo pan control.
// Project the source onto the listener's right axis. Only the 3D stage
// supplies direction when a mono sound feeds a spatial submix.
static std::int32_t SpatialBalance(float lateral) noexcept
{
    if(lateral == 0)
    {
        return 0;
    }
    const float side = std::min(std::abs(lateral), 1.f);
    const auto farEar = AmplitudeToVolume(std::sqrt((1.f - side) / (1.f + side)));
    return lateral < 0 ? farEar : -farEar;
}

void HostVoiceVolume(const VoiceSettings& voice, std::uint32_t hostChannels,
                     std::int32_t& volume, std::int32_t& pan, StereoLevels* levels) noexcept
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
    StereoLevels sends{};
    const bool stereo = levels && voice.channels == 2 && hostChannels == 2;
    if(stereo)
    {
        sends = { attenuation(0, MixBinSide::Left), attenuation(1, MixBinSide::Right),
                  attenuation(0, MixBinSide::Right), attenuation(1, MixBinSide::Left) };
        left = std::max(sends.left, sends.rightToLeft);
        right = std::max(sends.right, sends.leftToRight);
    }
    else if(pairsPerChannel != 0)
    {
        for(std::uint32_t channel = 0; channel < voice.channels; ++channel)
        {
            left = std::max(left, attenuation(channel, MixBinSide::Left));
            right = std::max(right, attenuation(channel, MixBinSide::Right));
        }
    }

    const auto common = static_cast<std::int64_t>(voice.volume) - voice.headroom + SpatialAttenuation(voice);
    if(hostChannels <= 2)
    {
        const auto balance = SpatialBalance(HostVoiceDirection(voice, 0).x);
        left = ClampVolume(left - std::max(balance, 0));
        right = ClampVolume(right + std::min(balance, 0));
        if(stereo)
        {
            const auto send = [common](int level, int offset)
            {
                return level == kVolumeMin ? kVolumeMin : ClampVolume(common + level + offset);
            };
            const auto toLeft = -std::max(balance, 0);
            const auto toRight = std::min(balance, 0);
            *levels = { send(sends.left, toLeft), send(sends.right, toRight),
                        send(sends.leftToRight, toRight), send(sends.rightToLeft, toLeft) };
        }
    }
    else
    {
        left = right = std::max(left, right);
    }

    volume = ClampVolume(common + std::max(left, right));
    const std::int64_t balance = static_cast<std::int64_t>(right) - left;
    pan = balance < -10000 ? -10000
                           : (balance > 10000 ? 10000 : static_cast<std::int32_t>(balance));
    if(levels && !stereo)
    {
        *levels = { volume - std::max(pan, 0), volume + std::min(pan, 0) };
    }
}
} // namespace cxbx::audio
