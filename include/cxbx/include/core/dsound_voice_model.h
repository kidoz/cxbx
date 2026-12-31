// The settings of an Xbox DirectSound voice as dsound.lib keeps them
// (CDirectSoundVoiceSettings), and the volume, pan and rate a host buffer
// needs to play one. A voice is a static buffer or a stream; a mix-in buffer
// is a voice that other voices play into with SetOutputBuffer. The model is
// pure: no emulator state and no host calls, so it is unit-tested on the
// host.

#pragma once

#include "core/audio_mixer.h"
#include <cstdint>
#include <span>

namespace cxbx::audio
{
// DSMIXBIN_ASSIGNMENT_MAX and DSMIXBIN_COUNT.
inline constexpr std::uint32_t kVoiceMixBinCapacity = 8;
inline constexpr std::uint32_t kMixBinCount = 32;

// DSBVOLUME_MIN, DSBVOLUME_MAX, DSBPITCH_MIN and DSBPITCH_MAX.
inline constexpr std::int32_t kVolumeMin = -10000;
inline constexpr std::int32_t kVolumeMax = 0;
inline constexpr std::int32_t kPitchMin = -32767;
inline constexpr std::int32_t kPitchMax = 8191;

// The XDK documents no name for the headroom a 2D voice starts with.
inline constexpr std::int32_t kDefaultHeadroom = 600;

// DSMIXBIN_*.
enum MixBin : std::uint32_t
{
    MixBinFrontLeft = 0,
    MixBinFrontRight = 1,
    MixBinFrontCenter = 2,
    MixBinLowFrequency = 3,
    MixBinBackLeft = 4,
    MixBinBackRight = 5,
    MixBinXtalkFrontLeft = 6,
    MixBinXtalkFrontRight = 7,
    MixBinXtalkBackLeft = 8,
    MixBinXtalkBackRight = 9,
    MixBinI3DL2 = 10,
    MixBinSubMix = 31
};

// DSBCAPS_* as the Xbox defines them (DSSTREAMCAPS_* share the 3D one). Host
// DirectSound reuses the values for other meanings.
enum VoiceFlag : std::uint32_t
{
    VoiceCtrl3D = 0x00000010,
    VoiceMixIn = 0x00002000,
    VoiceFxIn = 0x00080000,
    VoiceFxIn2 = 0x00100000,

    // Not in the public headers: dsound.lib tests it at the side of
    // DSBCAPS_CTRL3D, and a voice carrying it takes the 3D mixbins and no
    // headroom as a 3D voice does.
    VoiceInternal3D = 0x00200000,
    // Allocates a calculator result independently of the 3D speaker routing.
    VoiceExternalData = 0x00400000
};

struct MixBinVolumePair
{
    std::uint32_t mixBin;
    std::int32_t volume;
};

// Standalone calculator records shared with the 32-bit guest. The curve
// address is interpreted only by the HLE boundary, never by the mixer.
struct Vector3
{
    float x, y, z;
    bool operator==(const Vector3&) const = default;
};

struct Listener3D
{
    std::uint32_t changes, valid;
    Vector3 position, velocity, front, up;
    float distanceFactor, rolloffFactor, dopplerFactor;
    Vector3 right;
};

struct Source3D
{
    std::uint32_t changes, valid;
    Vector3 position, velocity;
    std::uint32_t insideAngle, outsideAngle;
    Vector3 cone;
    std::int32_t outsideVolume;
    float minimum, maximum;
    std::uint32_t mode;
    float distanceFactor, rolloffFactor, dopplerFactor;
    std::uint32_t curveAddress, curveCount, flags;
    Vector3 direction;
    float distance, radialSpeed, coneAngle, azimuth, elevation;
};

struct VoiceData3D
{
    std::uint32_t changes;
    std::int32_t distance, cone, front, rear, sides, center, direct, room, doppler;
    float azimuth, elevation;
    std::uint32_t directFilter, roomFilter;
};

static_assert(sizeof(Listener3D) == 80 && sizeof(Source3D) == 124 &&
              sizeof(VoiceData3D) == 56);

void Calculate3D(Listener3D& listener, Source3D* source) noexcept;
void CalculateVoiceData(const Listener3D& listener, const Source3D& source,
                        std::span<const float> curve, VoiceData3D& data) noexcept;

struct VoiceSettings
{
    std::uint32_t flags = 0;    // The DSBCAPS_* the voice was created with
    std::uint32_t channels = 0; // Of the voice's format
    std::uint32_t mixBinCount = 0;
    std::uint8_t mixBins[kVoiceMixBinCapacity] = {};

    // In hundredths of a decibel, one per mixbin: the assignment sets the
    // volume of each mixbin it names.
    std::int32_t mixBinVolume[kMixBinCount] = {};

    std::int32_t pitch = 0;
    std::int32_t volume = kVolumeMax;

    // The attenuation the voice adds on its own. A voice plays at
    // mixbin volume + volume - headroom.
    std::int32_t headroom = 0;

    // Of a mix-in buffer: the mixbin the voices routed into it are put on.
    // DSMIXBIN_SUBMIX for DSBCAPS_MIXIN, dwInputMixBin for DSBCAPS_FXIN.
    std::uint32_t inputMixBin = 0;

    // The mix-in buffer the voice plays into, null when the voice plays to
    // its own mixbins.
    const VoiceSettings* output = nullptr;

    // Keep absolute guest settings intact across updates and mode switches.
    VoiceData3D spatial = {};
    bool useSpatial = true;
    bool hasSpatialFrame = false;
};

struct VoiceProperties
{
    std::uint32_t mixBinCount = 0;
    MixBinVolumePair mixBinVolumePairs[kVoiceMixBinCapacity] = {};
    std::int32_t pitch = 0;
};

// XAudioCalculatePitch: 4096 * log2(frequency / 48000), rounded to nearest.
// The pitch of 0 Hz is the smallest there is.
[[nodiscard]] std::int32_t CalculatePitch(std::uint32_t frequency) noexcept;

// Math::AmplitudeToVolume of dsound.lib: 2000 * log10(amplitude) in
// hundredths of a decibel, truncated toward zero. At or below 0 is
// DSBVOLUME_MIN, 1 and above are DSBVOLUME_MAX.
[[nodiscard]] std::int32_t AmplitudeToVolume(float amplitude) noexcept;

// A buffer that receives other voices through SetOutputBuffer and puts them
// on one mixbin: DSBCAPS_MIXIN or DSBCAPS_FXIN. An FXIN2 buffer is played by
// the title and takes no mixbins from the voices pointed at it.
[[nodiscard]] constexpr bool IsMixInDestination(const VoiceSettings& voice) noexcept
{
    return (voice.flags & (VoiceMixIn | VoiceFxIn)) != 0;
}

// The headroom a voice starts with: none for a mix-in destination or a 3D
// voice, kDefaultHeadroom for a 2D one.
[[nodiscard]] constexpr std::int32_t DefaultHeadroom(std::uint32_t flags) noexcept
{
    constexpr std::uint32_t kNoHeadroom =
        VoiceMixIn | VoiceFxIn | VoiceFxIn2 | VoiceCtrl3D | VoiceInternal3D;
    return (flags & kNoHeadroom) != 0 ? 0 : kDefaultHeadroom;
}

[[nodiscard]] constexpr std::int32_t DopplerPitch(const VoiceSettings& voice) noexcept
{
    return voice.useSpatial ? voice.spatial.doppler : 0;
}

// A source using an external calculator can share a directional mix-in
// with other sources. Keep its individual curve and pitch in that case.
[[nodiscard]] constexpr bool HasSourceFrame(const VoiceSettings& voice) noexcept
{
    return voice.hasSpatialFrame && voice.useSpatial && (voice.flags & VoiceExternalData) != 0 &&
           voice.output != nullptr && (voice.output->flags & VoiceInternal3D) != 0 &&
           IsMixInDestination(*voice.output);
}

// The pitch the hardware plays the voice at. The pitch of the mix-in buffer
// a voice plays into is added to the voice's own -- the sources of a 3D
// mix-in buffer are what a Doppler shift moves -- and a mix-in buffer
// itself plays at pitch 0 whatever was set on it.
[[nodiscard]] constexpr std::int32_t EffectivePitch(const VoiceSettings& voice) noexcept
{
    if((voice.flags & (VoiceMixIn | VoiceFxIn | VoiceFxIn2)) != 0)
    {
        return 0;
    }

    // Sum in 64 bits: guest pitch values are not range-checked before they
    // are stored, so two extreme pitches must saturate instead of overflowing.
    std::int64_t pitch = static_cast<std::int64_t>(voice.pitch) + DopplerPitch(voice);
    if(voice.output != nullptr)
    {
        pitch += voice.output->pitch;
        if(!HasSourceFrame(voice))
        {
            pitch += DopplerPitch(*voice.output);
        }
    }
    // Spelled out: the emulator's translation units have min and max as
    // macros.
    return pitch < kPitchMin ? kPitchMin
                             : (pitch > kPitchMax ? kPitchMax
                                                  : static_cast<std::int32_t>(pitch));
}

// CDirectSoundVoiceSettings::SetMixBins: a null request selects the default
// assignment, otherwise the pairs are assigned in the order given, up to the
// eight a voice holds. The defaults are the 3D mixbins for a 3D voice, none
// for a voice routed into a mix-in buffer, else the speakers of the voice's
// channel count. A voice routed into a mix-in buffer keeps one copy of the
// buffer's input mixbin per channel after whatever else it is assigned.
void SetMixBins(VoiceSettings& voice, const MixBinVolumePair* pairs,
                std::uint32_t count) noexcept;

// CDirectSoundVoiceSettings::SetMixBinVolumes: the volumes of the named
// mixbins. The assignment does not change, so a mixbin the voice is not on
// only remembers its volume.
void SetMixBinVolumes(VoiceSettings& voice, const MixBinVolumePair* pairs,
                      std::uint32_t count) noexcept;

// Early DirectSound passes a bit mask, with one packed volume per set bit.
void SetMixBinMask(VoiceSettings& voice, std::uint32_t mask) noexcept;
void SetMaskedVolumes(VoiceSettings& voice, std::uint32_t mask, std::span<const std::int32_t> volumes) noexcept;

// CDirectSoundVoiceSettings::SetOutputBuffer. Routing a voice into a mix-in
// buffer resets its assignment to that buffer's input mixbin, one copy per
// channel, at the volume of a channel's share of the voice's power; a null
// output removes the input mixbin of the previous one and keeps the rest of
// the assignment. An output that is no mix-in destination only links the
// voice, for its pitch.
void SetOutputBuffer(VoiceSettings& voice, const VoiceSettings* output) noexcept;

// What IDirectSoundBuffer::GetVoiceProperties reports: the assignment with
// the volume the hardware applies to each pair (before its rounding to
// 1/64 dB), pairs the voice does not use as unused, and the pitch it plays
// at. The HLE reports individual spatial levels separately.
[[nodiscard]] VoiceProperties ReadVoiceProperties(const VoiceSettings& voice) noexcept;

// Unit vector in listener space for mono host spatialization.
[[nodiscard]] Vector3 HostVoiceDirection(const VoiceSettings& voice, std::int32_t pan) noexcept;

// The volume and pan of a host buffer that plays the voice on two speakers.
// The hardware spreads the mixbin pairs evenly over the voice's channels and
// plays a pair at its mixbin's volume plus the voice's; through a mix-in
// buffer, at the buffer's mixbin volumes and volume too. Host DirectSound
// has one volume and a pan, so each host channel is put at the least
// attenuation of its pairs toward each side. A voice on no mixbin that
// reaches a speaker is silent. `hostChannels` is the channel count of the
// host buffer; above two, one volume cannot place the voice, so both sides
// get the louder one. The mixer also accepts independent sends for each
// stereo source channel, including both channels feeding one mix-in.
void HostVoiceVolume(const VoiceSettings& voice, std::uint32_t hostChannels,
                     std::int32_t& volume, std::int32_t& pan, StereoLevels* levels = nullptr) noexcept;
} // namespace cxbx::audio
