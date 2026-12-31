#include "core/apu_voice.h"
#include "core/xact_parameter.h"
#include "core/dsound_voice_model.h"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

namespace
{
// An end cursor still has one sample left. Only a one-shot becomes idle.
using cxbx::audio::AdvanceVoice;
static_assert(!AdvanceVoice(0, 3, 0, 4, 1).ended);
static_assert(AdvanceVoice(0, 4, 0, 4, 1).ended);
static_assert(AdvanceVoice(0, 4, 0, 4, 1).offset == 4);
static_assert(!AdvanceVoice(0, 4, 0, 4, 0).ended);
static_assert(!AdvanceVoice(cxbx::audio::VoiceMultipass, 0, 0, 0, 480).ended);
static_assert(AdvanceVoice(cxbx::audio::VoiceMultipass, 7, 0, 100, 48).offset == 7);
static_assert(!AdvanceVoice(cxbx::audio::VoiceStream, 4, 0, 4, 1).ended);
static_assert(!AdvanceVoice(cxbx::audio::VoicePersist, 4, 0, 4, 1).ended);
static_assert(!AdvanceVoice(cxbx::audio::VoiceLoop, 4, 2, 4, 8).ended);
static_assert(AdvanceVoice(cxbx::audio::VoiceLoop, 4, 2, 4, 8).offset == 3);
static_assert(AdvanceVoice(0, 4, 0, 4, 0xffffffffu).ended);

using cxbx::audio::kPitchMin;
using cxbx::audio::kVolumeMin;
using cxbx::audio::MixBinBackLeft;
using cxbx::audio::MixBinBackRight;
using cxbx::audio::MixBinFrontCenter;
using cxbx::audio::MixBinFrontLeft;
using cxbx::audio::MixBinFrontRight;
using cxbx::audio::MixBinI3DL2;
using cxbx::audio::MixBinLowFrequency;
using cxbx::audio::MixBinSubMix;
using cxbx::audio::MixBinVolumePair;
using cxbx::audio::VoiceFxIn;
using cxbx::audio::VoiceMixIn;
using cxbx::audio::VoiceProperties;
using cxbx::audio::VoiceSettings;

// A 2D stereo voice on the default mixbins, at 22050 Hz.
VoiceSettings StereoVoice()
{
    VoiceSettings voice;
    voice.channels = 2;
    voice.pitch = cxbx::audio::CalculatePitch(22050);
    voice.headroom = cxbx::audio::DefaultHeadroom(voice.flags);
    cxbx::audio::SetMixBins(voice, nullptr, 0);
    return voice;
}

// A 2D mono voice on the default mixbins.
VoiceSettings MonoVoice()
{
    VoiceSettings voice;
    voice.channels = 1;
    voice.headroom = cxbx::audio::DefaultHeadroom(voice.flags);
    cxbx::audio::SetMixBins(voice, nullptr, 0);
    return voice;
}

// A DSBCAPS_MIXIN buffer on the two front speakers, as the XDK creates one:
// no format of its own (dsound.lib gives it a mono 48 kHz one) and no
// headroom.
VoiceSettings MixInBuffer()
{
    VoiceSettings buffer;
    buffer.flags = VoiceMixIn;
    buffer.channels = 1;
    buffer.inputMixBin = MixBinSubMix;
    buffer.headroom = cxbx::audio::DefaultHeadroom(buffer.flags);
    const MixBinVolumePair frontPair[2] = {
        { MixBinFrontLeft, 0 },
        { MixBinFrontRight, 0 }
    };
    cxbx::audio::SetMixBins(buffer, frontPair, 2);
    return buffer;
}

bool AssignmentIs(const VoiceSettings& voice, std::initializer_list<std::uint32_t> mixBins)
{
    if(voice.mixBinCount != mixBins.size())
    {
        return false;
    }

    std::uint32_t i = 0;
    for(const std::uint32_t mixBin : mixBins)
    {
        if(voice.mixBins[i++] != mixBin)
        {
            return false;
        }
    }

    return true;
}

bool PairIs(const VoiceProperties& properties, std::uint32_t index,
            std::uint32_t mixBin, std::int32_t volume)
{
    const MixBinVolumePair& pair = properties.mixBinVolumePairs[index];
    return pair.mixBin == mixBin && pair.volume == volume;
}

// Whether a host buffer with `hostChannels` channels plays the voice at the
// volume and the pan given.
bool HostVolumeIs(const VoiceSettings& voice, std::uint32_t hostChannels,
                  std::int32_t volume, std::int32_t pan)
{
    std::int32_t actualVolume = 1;
    std::int32_t actualPan = 1;
    cxbx::audio::HostVoiceVolume(voice, hostChannels, actualVolume, actualPan);
    return actualVolume == volume && actualPan == pan;
}

void Assign(VoiceSettings& voice, std::initializer_list<MixBinVolumePair> pairs)
{
    const MixBinVolumePair* first = pairs.begin();
    cxbx::audio::SetMixBins(voice, first, static_cast<std::uint32_t>(pairs.size()));
}
} // namespace

int main()
{
    // The library's pitch of a rate, and its volume of an amplitude.
    if(cxbx::audio::CalculatePitch(48000) != 0 ||
       cxbx::audio::CalculatePitch(22050) != -4597 ||
       cxbx::audio::CalculatePitch(44100) != -501 ||
       cxbx::audio::CalculatePitch(11025) != -8693 ||
       cxbx::audio::CalculatePitch(96000) != 4096 ||
       cxbx::audio::CalculatePitch(0) != kPitchMin)
    {
        return 1;
    }

    if(cxbx::audio::AmplitudeToVolume(0.5f) != -602 ||
       cxbx::audio::AmplitudeToVolume(1.0f / 6.0f) != -1556 ||
       cxbx::audio::AmplitudeToVolume(0.25f) != -1204 ||
       cxbx::audio::AmplitudeToVolume(1.0f) != 0 ||
       cxbx::audio::AmplitudeToVolume(2.0f) != 0 ||
       cxbx::audio::AmplitudeToVolume(0.0f) != kVolumeMin ||
       cxbx::audio::AmplitudeToVolume(-1.0f) != kVolumeMin)
    {
        return 2;
    }

    // "The default value is zero for 3D voices and submixes, while the
    // default value for 2D voices is 600."
    if(cxbx::audio::DefaultHeadroom(0) != 600 ||
       cxbx::audio::DefaultHeadroom(0x00000020) != 600 ||
       cxbx::audio::DefaultHeadroom(cxbx::audio::VoiceCtrl3D) != 0 ||
       cxbx::audio::DefaultHeadroom(cxbx::audio::VoiceInternal3D) != 0 ||
       cxbx::audio::DefaultHeadroom(VoiceMixIn) != 0 ||
       cxbx::audio::DefaultHeadroom(VoiceFxIn) != 0 ||
       cxbx::audio::DefaultHeadroom(cxbx::audio::VoiceFxIn2) != 0)
    {
        return 3;
    }

    // A fresh 2D voice: the speakers of its channel count, each 6 dB down
    // with nothing set on it, and the pitch of its format's rate.
    const VoiceSettings stereo = StereoVoice();
    const VoiceProperties stereoProperties = cxbx::audio::ReadVoiceProperties(stereo);
    if(stereo.headroom != 600 || !AssignmentIs(stereo, { MixBinFrontLeft, MixBinFrontRight }) ||
       stereoProperties.mixBinCount != 2 ||
       !PairIs(stereoProperties, 0, MixBinFrontLeft, -600) ||
       !PairIs(stereoProperties, 1, MixBinFrontRight, -600) ||
       !PairIs(stereoProperties, 7, 0xFFFFFFFFu, kVolumeMin) ||
       stereoProperties.pitch != -4597 ||
       !HostVolumeIs(stereo, 2, -600, 0))
    {
        return 4;
    }

    {
        using namespace cxbx::audio;
        auto routed = stereo;
        StereoLevels levels;
        std::int32_t volume, pan;
        Assign(routed, { { MixBinFrontRight, -200 }, { MixBinFrontLeft, -300 } });
        HostVoiceVolume(routed, 2, volume, pan, &levels);
        if(levels != StereoLevels{ kVolumeMin, kVolumeMin, -800, -900 } || volume != -800 || pan != 100)
        {
            return 35;
        }
        Assign(routed, { { MixBinFrontLeft, -100 }, { MixBinBackLeft, -500 } });
        HostVoiceVolume(routed, 2, volume, pan, &levels);
        if(levels != StereoLevels{ -700, kVolumeMin, kVolumeMin, -1100 })
        {
            return 36;
        }
    }

    // A mix-in buffer is no 3D voice: it takes the speakers of its channel
    // count for a null assignment, and no headroom.
    VoiceSettings mixIn = MixInBuffer();
    mixIn.mixBinCount = 1;
    cxbx::audio::SetMixBins(mixIn, nullptr, 0);
    if(mixIn.headroom != 0 ||
       !AssignmentIs(mixIn, { MixBinFrontLeft, MixBinFrontRight }) ||
       !cxbx::audio::IsMixInDestination(mixIn) ||
       cxbx::audio::ReadVoiceProperties(mixIn).pitch != 0)
    {
        return 5;
    }

    // A 3D voice takes the 3D table for a null assignment; pairs named are
    // assigned as given, whatever the voice's flags.
    VoiceSettings threeD;
    threeD.flags = cxbx::audio::VoiceCtrl3D;
    threeD.channels = 1;
    threeD.headroom = cxbx::audio::DefaultHeadroom(threeD.flags);
    cxbx::audio::SetMixBins(threeD, nullptr, 0);
    const bool threeDTable = AssignmentIs(threeD, { 6, 8, 7, 9, 10 });
    const VoiceProperties threeDProperties = cxbx::audio::ReadVoiceProperties(threeD);
    const MixBinVolumePair namedPair[1] = { { MixBinFrontCenter, -100 } };
    cxbx::audio::SetMixBins(threeD, namedPair, 1);
    if(threeD.headroom != 0 || !threeDTable ||
       !PairIs(threeDProperties, 0, 6, 0) ||
       !PairIs(threeDProperties, 4, 10, 0) ||
       !AssignmentIs(threeD, { MixBinFrontCenter }) ||
       threeD.mixBinVolume[MixBinFrontCenter] != -100 ||
       threeDProperties.pitch != 0)
    {
        return 6;
    }

    // The default speakers by channel count.
    VoiceSettings quad;
    quad.channels = 4;
    cxbx::audio::SetMixBins(quad, nullptr, 0);
    VoiceSettings six;
    six.channels = 6;
    cxbx::audio::SetMixBins(six, nullptr, 0);
    VoiceSettings mono = MonoVoice();
    if(!AssignmentIs(quad, { MixBinFrontLeft, MixBinFrontRight, MixBinBackLeft, MixBinBackRight }) ||
       !AssignmentIs(six, { MixBinFrontLeft, MixBinFrontRight, MixBinFrontCenter,
                            MixBinLowFrequency, MixBinBackLeft, MixBinBackRight }) ||
       !AssignmentIs(mono, { MixBinFrontLeft, MixBinFrontRight }))
    {
        return 7;
    }

    // Routing a stereo voice into a mix-in buffer: on the buffer's input
    // mixbin once per channel, each channel at a half of the voice's power,
    // and through the buffer to its speakers.
    VoiceSettings routedStereo = StereoVoice();
    cxbx::audio::SetOutputBuffer(routedStereo, &mixIn);
    const VoiceProperties routedProperties = cxbx::audio::ReadVoiceProperties(routedStereo);
    if(!AssignmentIs(routedStereo, { MixBinSubMix, MixBinSubMix }) ||
       routedStereo.mixBinVolume[MixBinSubMix] != -602 ||
       routedProperties.mixBinCount != 2 ||
       !PairIs(routedProperties, 0, MixBinSubMix, -1202) ||
       !PairIs(routedProperties, 1, MixBinSubMix, -1202) ||
       routedProperties.pitch != -4597 ||
       !HostVolumeIs(routedStereo, 2, -1202, 0))
    {
        return 8;
    }

    // A mono voice keeps its whole power.
    VoiceSettings routedMono = MonoVoice();
    cxbx::audio::SetOutputBuffer(routedMono, &mixIn);
    if(!AssignmentIs(routedMono, { MixBinSubMix }) ||
       routedMono.mixBinVolume[MixBinSubMix] != 0 ||
       !HostVolumeIs(routedMono, 1, -600, 0))
    {
        return 9;
    }

    // The buffer's mixbin volumes place the voices it plays.
    const MixBinVolumePair quietRight[1] = { { MixBinFrontRight, -1000 } };
    cxbx::audio::SetMixBinVolumes(mixIn, quietRight, 1);
    if(!HostVolumeIs(routedMono, 1, -600, -1000))
    {
        return 10;
    }

    // So does the buffer's volume, and its headroom.
    mixIn = MixInBuffer();
    mixIn.volume = -500;
    if(!HostVolumeIs(routedStereo, 2, -1702, 0))
    {
        return 11;
    }

    mixIn.headroom = 200;
    if(!HostVolumeIs(routedStereo, 2, -1902, 0))
    {
        return 12;
    }

    // The pitch of the buffer is added to the pitch of its sources; the
    // buffer itself plays at pitch 0.
    mixIn.volume = 0;
    mixIn.headroom = 0;
    mixIn.pitch = 1024;
    if(cxbx::audio::EffectivePitch(routedStereo) != -3573 ||
       cxbx::audio::ReadVoiceProperties(routedStereo).pitch != -3573 ||
       cxbx::audio::EffectivePitch(mixIn) != 0 ||
       cxbx::audio::EffectivePitch(stereo) != -4597)
    {
        return 13;
    }

    // "SetOutputBuffer will reset your mixbins assignments, but you're free
    // to call SetMixBins after that."
    VoiceSettings reAssigned = StereoVoice();
    cxbx::audio::SetOutputBuffer(reAssigned, &mixIn);
    cxbx::audio::SetMixBins(reAssigned, nullptr, 0);
    const bool nullKeepsInput = AssignmentIs(reAssigned, { MixBinSubMix, MixBinSubMix });
    Assign(reAssigned, { { MixBinFrontLeft, 0 }, { MixBinFrontRight, 0 } });
    const VoiceProperties reAssignedProperties = cxbx::audio::ReadVoiceProperties(reAssigned);
    if(!nullKeepsInput ||
       !AssignmentIs(reAssigned, { MixBinFrontLeft, MixBinFrontRight, MixBinSubMix, MixBinSubMix }) ||
       !PairIs(reAssignedProperties, 0, MixBinFrontLeft, -600) ||
       !PairIs(reAssignedProperties, 1, MixBinFrontRight, -600) ||
       !PairIs(reAssignedProperties, 2, MixBinSubMix, -1202) ||
       !PairIs(reAssignedProperties, 3, MixBinSubMix, -1202) ||
       !HostVolumeIs(reAssigned, 2, -600, 0))
    {
        return 14;
    }

    // Naming the input mixbin itself adds no copy.
    Assign(reAssigned, { { MixBinSubMix, -1000 }, { MixBinSubMix, -1000 } });
    if(!AssignmentIs(reAssigned, { MixBinSubMix, MixBinSubMix }) ||
       !HostVolumeIs(reAssigned, 2, -1600, 0))
    {
        return 15;
    }

    // "If you set the mixbins after calling SetOutputBuffer, they'll be
    // preserved if you call SetOutputBuffer(NULL)."
    Assign(reAssigned, { { MixBinFrontLeft, 0 }, { MixBinFrontRight, 0 } });
    cxbx::audio::SetOutputBuffer(reAssigned, nullptr);
    const bool preserved = AssignmentIs(reAssigned, { MixBinFrontLeft, MixBinFrontRight }) &&
                           HostVolumeIs(reAssigned, 2, -600, 0);
    cxbx::audio::SetOutputBuffer(routedStereo, nullptr);
    if(!preserved || !AssignmentIs(routedStereo, {}) ||
       cxbx::audio::ReadVoiceProperties(routedStereo).mixBinCount != 0 ||
       !HostVolumeIs(routedStereo, 2, kVolumeMin, 0))
    {
        return 16;
    }

    // Routing elsewhere replaces the previous input mixbin. A DSBCAPS_FXIN
    // buffer takes the mixbin of its descriptor.
    VoiceSettings fxIn = MixInBuffer();
    fxIn.flags = VoiceFxIn;
    fxIn.inputMixBin = 14;
    fxIn.pitch = -501;
    const MixBinVolumePair rightPair[1] = { { MixBinFrontRight, 0 } };
    cxbx::audio::SetMixBins(fxIn, rightPair, 1);
    VoiceSettings moved = StereoVoice();
    cxbx::audio::SetOutputBuffer(moved, &mixIn);
    cxbx::audio::SetOutputBuffer(moved, &fxIn);
    if(!cxbx::audio::IsMixInDestination(fxIn) ||
       !AssignmentIs(moved, { 14, 14 }) || moved.mixBinVolume[14] != -602 ||
       moved.mixBinVolume[MixBinSubMix] != -602 ||
       cxbx::audio::EffectivePitch(moved) != -5098 ||
       !HostVolumeIs(moved, 2, -1202, 9398))
    {
        return 17;
    }

    // An output that is no mix-in destination only lends its pitch.
    VoiceSettings plain;
    plain.channels = 2;
    plain.pitch = 2048;
    cxbx::audio::SetMixBins(plain, nullptr, 0);
    VoiceSettings linked = StereoVoice();
    cxbx::audio::SetOutputBuffer(linked, &plain);
    const bool linkedAssignment =
        AssignmentIs(linked, { MixBinFrontLeft, MixBinFrontRight }) &&
        HostVolumeIs(linked, 2, -600, 0) && cxbx::audio::EffectivePitch(linked) == -2549;
    cxbx::audio::SetOutputBuffer(linked, nullptr);
    if(cxbx::audio::IsMixInDestination(plain) || !linkedAssignment ||
       cxbx::audio::EffectivePitch(linked) != -4597 ||
       !AssignmentIs(linked, { MixBinFrontLeft, MixBinFrontRight }))
    {
        return 18;
    }

    // A voice that plays straight to its mixbins: each channel toward the
    // speakers its mixbins feed, and nowhere when none does.
    VoiceSettings leftOnly = StereoVoice();
    Assign(leftOnly, { { MixBinFrontLeft, 0 } });
    VoiceSettings quietLeft = StereoVoice();
    Assign(quietLeft, { { MixBinFrontLeft, -2000 }, { MixBinFrontRight, 0 } });
    VoiceSettings center = StereoVoice();
    Assign(center, { { MixBinFrontCenter, 0 }, { MixBinLowFrequency, 0 } });
    VoiceSettings reverb = StereoVoice();
    Assign(reverb, { { MixBinI3DL2, 0 }, { MixBinI3DL2, 0 } });
    VoiceSettings monoLeft = MonoVoice();
    Assign(monoLeft, { { MixBinFrontLeft, 0 } });
    if(!HostVolumeIs(leftOnly, 2, kVolumeMin, 0) ||
       !HostVolumeIs(quietLeft, 2, -600, 2000) ||
       !HostVolumeIs(center, 2, -600, 0) ||
       !HostVolumeIs(reverb, 2, kVolumeMin, 0) ||
       !HostVolumeIs(monoLeft, 1, -600, -10000) ||
       !HostVolumeIs(monoLeft, 6, -600, 0))
    {
        return 19;
    }

    // SetMixBinVolumes changes a volume without reassigning; a mixbin the
    // voice is not on only remembers its volume.
    VoiceSettings volumes = StereoVoice();
    Assign(volumes, { { MixBinLowFrequency, 0 } });
    const MixBinVolumePair remembered[1] = { { MixBinLowFrequency, -777 } };
    cxbx::audio::SetMixBinVolumes(volumes, remembered, 1);
    const bool rememberedVolume = volumes.mixBinCount == 1 && volumes.mixBinVolume[MixBinLowFrequency] == -777 &&
                                  HostVolumeIs(volumes, 2, kVolumeMin, 0);
    Assign(volumes, { { MixBinFrontLeft, 0 }, { MixBinFrontRight, 0 } });
    const MixBinVolumePair attenuatedLeft[1] = { { MixBinFrontLeft, -1000 } };
    cxbx::audio::SetMixBinVolumes(volumes, attenuatedLeft, 1);
    if(!rememberedVolume || !HostVolumeIs(volumes, 2, -600, 1000))
    {
        return 20;
    }

    // "The values for SetHeadroom and SetVolume are additive": the true
    // volume is mixbin volume + volume - headroom.
    VoiceSettings attenuated = StereoVoice();
    attenuated.volume = -1000;
    const bool voiceVolume = HostVolumeIs(attenuated, 2, -1600, 0) &&
                             PairIs(cxbx::audio::ReadVoiceProperties(attenuated), 0, MixBinFrontLeft, -1600);
    attenuated.headroom = 0;
    if(!voiceVolume || !HostVolumeIs(attenuated, 2, -1000, 0) ||
       !HostVolumeIs(mono, 1, -600, 0))
    {
        return 21;
    }

    // Extreme guest values saturate instead of overflowing the 32-bit sums:
    // pitch addition, mix-bin/voice volume subtraction and pan balance.
    {
        VoiceSettings extremePitch = StereoVoice();
        extremePitch.pitch = (std::numeric_limits<std::int32_t>::max)();
        VoiceSettings extremeOutput = MixInBuffer();
        extremeOutput.pitch = (std::numeric_limits<std::int32_t>::max)();
        cxbx::audio::SetOutputBuffer(extremePitch, &extremeOutput);
        if(cxbx::audio::EffectivePitch(extremePitch) != cxbx::audio::kPitchMax)
        {
            return 22;
        }
        extremePitch.pitch = (std::numeric_limits<std::int32_t>::min)();
        extremeOutput.pitch = (std::numeric_limits<std::int32_t>::min)();
        if(cxbx::audio::EffectivePitch(extremePitch) != cxbx::audio::kPitchMin)
        {
            return 22;
        }
    }

    {
        VoiceSettings extreme = StereoVoice();
        extreme.volume = (std::numeric_limits<std::int32_t>::max)();
        extreme.headroom = (std::numeric_limits<std::int32_t>::min)();
        extreme.mixBinVolume[MixBinFrontLeft] = (std::numeric_limits<std::int32_t>::max)();
        extreme.mixBinVolume[MixBinFrontRight] = (std::numeric_limits<std::int32_t>::min)();
        const VoiceProperties properties = cxbx::audio::ReadVoiceProperties(extreme);
        if(!PairIs(properties, 0, MixBinFrontLeft, cxbx::audio::kVolumeMax) ||
           !PairIs(properties, 1, MixBinFrontRight, cxbx::audio::kVolumeMax) ||
           !HostVolumeIs(extreme, 2, cxbx::audio::kVolumeMax, -10000))
        {
            return 23;
        }

        extreme.volume = (std::numeric_limits<std::int32_t>::min)();
        extreme.headroom = (std::numeric_limits<std::int32_t>::max)();
        extreme.mixBinVolume[MixBinFrontLeft] = (std::numeric_limits<std::int32_t>::min)();
        extreme.mixBinVolume[MixBinFrontRight] = (std::numeric_limits<std::int32_t>::max)();
        if(!PairIs(cxbx::audio::ReadVoiceProperties(extreme), 1, MixBinFrontRight,
                   cxbx::audio::kVolumeMin) ||
           !HostVolumeIs(extreme, 2, cxbx::audio::kVolumeMin, 10000))
        {
            return 24;
        }
    }

    {
        // A corrupt mix-bin count cannot make the model read past its fixed
        // eight-entry assignment array.
        VoiceSettings forged = MixInBuffer();
        forged.mixBinCount = 0xFFFFFFFFu;
        forged.mixBins[0] = MixBinFrontLeft;
        VoiceSettings source = StereoVoice();
        cxbx::audio::SetOutputBuffer(source, &forged);
        std::int32_t volume = 1;
        std::int32_t pan = 1;
        cxbx::audio::HostVoiceVolume(source, 2, volume, pan);
        if(volume < cxbx::audio::kVolumeMin || volume > cxbx::audio::kVolumeMax ||
           pan < -10000 || pan > 10000)
        {
            return 25;
        }
    }

    // The title calculates a mono source and a directional mix-in separately.
    // A one-point curve fades from unity to silence over the distance range.
    {
        using namespace cxbx::audio;
        Listener3D listener = {};
        listener.front.z = listener.up.y = 1;
        listener.distanceFactor = listener.rolloffFactor = listener.dopplerFactor = 1;
        listener.position.x = 5;
        Source3D source = {};
        source.position.x = 7;
        source.velocity.x = -171;
        source.minimum = source.distanceFactor = source.rolloffFactor = source.dopplerFactor = 1;
        source.maximum = 3;
        source.insideAngle = source.outsideAngle = 360;
        constexpr float fade[] = { 0 };
        VoiceData3D frame = {};
        Calculate3D(listener, &source);
        CalculateVoiceData(listener, source, fade, frame);
        if(source.distance != 2 || source.radialSpeed != -171 || frame.distance != -602 ||
           frame.doppler != 2396 || std::abs(frame.azimuth - 90.f) > 0.001f)
        {
            return 26;
        }
        frame.changes = 0;
        CalculateVoiceData(listener, source, fade, frame);
        if(frame.changes != 0)
        {
            return 27;
        }

        VoiceSettings bus = MixInBuffer();
        bus.flags |= VoiceInternal3D;
        bus.spatial = frame;
        bus.hasSpatialFrame = true;
        VoiceSettings sound = MonoVoice();
        sound.flags |= VoiceExternalData;
        sound.spatial = frame;
        sound.hasSpatialFrame = true;
        SetOutputBuffer(sound, &bus);
        if(!HostVolumeIs(sound, 1, -1202, 10000) || EffectivePitch(sound) != sound.pitch + 2396)
        {
            return 28;
        }
        listener.front.z = -1;
        Calculate3D(listener, &source);
        CalculateVoiceData(listener, source, fade, frame);
        bus.spatial.azimuth = frame.azimuth;
        if(!HostVolumeIs(sound, 1, -1202, -10000) || HostVoiceDirection(sound, 0).x > -0.999f)
        {
            return 29;
        }
        sound.useSpatial = bus.useSpatial = false;
        if(!HostVolumeIs(sound, 1, -600, 0) || EffectivePitch(sound) != sound.pitch)
        {
            return 30;
        }

        source.mode = 1;
        source.position = { 0, 0, 2 };
        source.velocity = { 0, 0, 171 };
        source.cone = { 0, 0, 1 };
        source.insideAngle = 60;
        source.outsideAngle = 120;
        source.outsideVolume = -900;
        Calculate3D(listener, &source);
        CalculateVoiceData(listener, source, {}, frame);
        if(frame.azimuth != 0 || frame.distance != -602 || frame.doppler != -4096 ||
           frame.cone != -900)
        {
            return 31;
        }
        source.flags = 4;
        source.position.z = 3;
        Calculate3D(listener, &source);
        CalculateVoiceData(listener, source, {}, frame);
        if(frame.distance != kVolumeMin)
        {
            return 32;
        }
        source.mode = 2;
        CalculateVoiceData(listener, source, fade, frame);
        if(frame.distance || frame.doppler || frame.cone || frame.azimuth || frame.elevation)
        {
            return 33;
        }
        source.mode = 0;
        source.position.x = (std::numeric_limits<float>::quiet_NaN)();
        source.velocity.z = (std::numeric_limits<float>::infinity)();
        Calculate3D(listener, &source);
        CalculateVoiceData(listener, source, fade, frame);
        if(!std::isfinite(frame.azimuth) || !std::isfinite(frame.elevation) || frame.doppler != 0)
        {
            return 34;
        }
        listener = {};
        listener.front = listener.up = { 1, 0, 0 };
        source.position = listener.front;
        Calculate3D(listener, &source);
        if(source.azimuth != 0 || source.elevation != 0 || listener.right != Vector3{ 0, 0, -1 })
        {
            return 37;
        }
    }

    {
        using namespace cxbx::audio;
        // A single linear gain control, no variation and one play event.
        std::array<std::uint8_t, 0xE4> bank{};
        bank[0x1C] = bank[0x1E] = bank[0x20] = bank[0x54] = 1;
        bank[0x4C] = 0xA4;
        bank[0xA4] = 1;
        bank[0xA5] = 0xA8;
        bank[0xAC] = 4;
        bank[0xB0] = 2;
        bank[0x14] = 0xB4;
        bank[0xB7] = 1;
        bank[0xB8] = 0xCC;
        bank[0xBC] = 'G';
        bank[0xD2] = 0x90;
        bank[0xD3] = 0xE8;
        bank[0xD4] = bank[0xD5] = 0xFF;
        const auto curve = XactVolumeCurve::Parse(bank);
        if(curve.count != 2 || curve.wave != 2 || curve.Volume(0.5f) != -3000)
            return 38;
        XactParameter param;
        param.Set(curve, 0, 0.5f, 2, false);
        if(param.volume || !param.Advance(curve) || param.volume != -6000 ||
           !param.Advance(curve) || param.volume != -3000 ||
           !param.Advance(curve) || param.volume || param.Advance(curve))
            return 39;
        param.Set(curve, 0.5f, -0.5f, 1, true);
        if(param.volume != -3000 || !param.Advance(curve) || param.volume != -6000 || param.Advance(curve))
            return 40;
        for(std::size_t n = 0; n < bank.size(); ++n)
            if(XactVolumeCurve::Parse(std::span(bank).first(n)).count)
                return 41;
        bank[0xB8] = 0xEB;
        if(XactVolumeCurve::Parse(bank).count)
            return 42;
    }
    {
        auto voice = MonoVoice();
        constexpr auto mask = (1u << 1) | (1u << 4) | (1u << 31);
        cxbx::audio::SetMixBinMask(voice, mask);
        const std::int32_t levels[] = { -100, -500, -900 };
        cxbx::audio::SetMaskedVolumes(voice, mask, levels);
        if(voice.mixBinCount != 3 || voice.mixBins[0] != 1 || voice.mixBins[1] != 4 ||
           voice.mixBins[2] != 31 || voice.mixBinVolume[1] != -100 ||
           voice.mixBinVolume[4] != -500 || voice.mixBinVolume[31] != -900)
        {
            return 43;
        }
        cxbx::audio::SetMaskedVolumes(voice, 1u << 4, {});
        if(voice.mixBinVolume[4] || voice.mixBinVolume[1] != -100)
        {
            return 44;
        }
        cxbx::audio::SetMixBinMask(voice, 0);
        if(voice.mixBinCount != 2 || voice.mixBins[0] != MixBinFrontLeft || voice.mixBins[1] != MixBinFrontRight)
        {
            return 45;
        }
    }
    return 0;
}
