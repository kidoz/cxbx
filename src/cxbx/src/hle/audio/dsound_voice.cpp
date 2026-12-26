#define _XBOXKRNL_LOCAL_
#include "dsound_voice.h"
#include "core/trace.h"
#include <cmath>
#include <cstring>

namespace cxbx::dsound
{
constexpr WORD kWaveFormatExtensible = 0xFFFE;

// The rate, in samples a second, a voice plays at. Pitch is absolute -- 4096
// to the octave whatever the format's rate -- and host DirectSound takes
// 100 to 100000 Hz.
static DWORD PitchToFrequency(LONG lPitch)
{
    const double rate = 48000.0 * std::exp2(static_cast<double>(lPitch) / 4096.0);
    return static_cast<DWORD>(max(100.0, min(100000.0, rate)));
}

// CDirectSoundVoice::SetPitch stores the pitch as given. The clamp to the
// hardware range is CMcpxVoiceClient::ConvertPitchValue's, and is applied
// where the pitch plays and where it is reported.
HRESULT SetVoicePitch(XTL::X_DSMixBinState* pState, LONG lPitch)
{
    pState->pitch = lPitch;
    return DS_OK;
}

static_assert(sizeof(XTL::X_DSMIXBINVOLUMEPAIR) == sizeof(cxbx::audio::MixBinVolumePair),
              "The voice model's pair must have the Xbox DSMIXBINVOLUMEPAIR layout");

// Copies a guest DSMIXBINS out of guest memory. The XDK trusts the count; a
// count past the eight assignments the hardware holds keeps the first eight.
static bool ReadMixBins(const XTL::X_DSMIXBINS* pMixBins,
                        cxbx::audio::MixBinVolumePair* pPairs,
                        DWORD& dwCount)
{
    if(IsBadReadPtr(pMixBins, sizeof(*pMixBins)))
    {
        return false;
    }

    dwCount = pMixBins->dwMixBinCount;
    if(dwCount > X_DSMIXBIN_ASSIGNMENT_MAX)
    {
        EmuWarning("Mix-bin count %lu exceeds the %u a voice can hold; keeping the first",
                   dwCount, X_DSMIXBIN_ASSIGNMENT_MAX);
        dwCount = X_DSMIXBIN_ASSIGNMENT_MAX;
    }

    if(dwCount == 0)
    {
        return true;
    }

    const DWORD bytes = dwCount * sizeof(XTL::X_DSMIXBINVOLUMEPAIR);
    if(IsBadReadPtr(pMixBins->lpMixBinVolumePairs, bytes))
    {
        return false;
    }

    std::memcpy(pPairs, pMixBins->lpMixBinVolumePairs, bytes);
    return true;
}

// CDirectSoundVoiceSettings::SetMixBins, on a guest request: a null one
// selects the default assignment.
HRESULT AssignMixBins(XTL::X_DSMixBinState* pState,
                      const XTL::X_DSMIXBINS* pMixBins)
{
    if(pMixBins == NULL)
    {
        cxbx::audio::SetMixBins(*pState, NULL, 0);
        return DS_OK;
    }

    cxbx::audio::MixBinVolumePair pairs[X_DSMIXBIN_ASSIGNMENT_MAX];
    DWORD count = 0;
    if(!ReadMixBins(pMixBins, pairs, count))
    {
        return DSERR_INVALIDPARAM;
    }

    cxbx::audio::SetMixBins(*pState, pairs, count);
    return DS_OK;
}

// IDirectSoundBuffer::SetFormat and the stream one: "SetFormat always resets
// the mixbin assignments". A WAVEFORMATEXTENSIBLE with a channel mask names
// them for an ordinary voice (one mixbin per set bit, lowest first), as
// CDirectSoundVoiceSettings::SetFormat does; otherwise the defaults of the
// new channel count apply.
HRESULT ResetMixBinsForFormat(XTL::X_DSMixBinState* pState,
                              const WAVEFORMATEX* pWaveFormat)
{
    pState->channels = pWaveFormat->nChannels;

    // A WAVEFORMATEXTENSIBLE is a WAVEFORMATEX, wValidBitsPerSample and
    // dwChannelMask (22 extra bytes, the mask at offset 20).
    if((pState->flags & (kXbVoiceCtrl3D | kXbVoiceMixin)) == 0 &&
       pWaveFormat->wFormatTag == kWaveFormatExtensible &&
       pWaveFormat->cbSize >= 22 &&
       !IsBadReadPtr(pWaveFormat, sizeof(WAVEFORMATEX) + 22))
    {
        DWORD dwChannelMask = 0;
        std::memcpy(&dwChannelMask, reinterpret_cast<const BYTE*>(pWaveFormat) + 20, sizeof(dwChannelMask));
        cxbx::audio::MixBinVolumePair pairs[X_DSMIXBIN_ASSIGNMENT_MAX];
        DWORD count = 0;
        for(DWORD bit = 0; bit < 32 && count < X_DSMIXBIN_ASSIGNMENT_MAX; ++bit)
        {
            if((dwChannelMask & (1u << bit)) != 0)
            {
                pairs[count].mixBin = bit;
                pairs[count].volume = 0;
                ++count;
            }
        }

        if(count != 0)
        {
            cxbx::audio::SetMixBins(*pState, pairs, count);
            return DS_OK;
        }
    }

    return AssignMixBins(pState, NULL);
}

// CDirectSoundVoiceSettings::SetMixBinVolumes, on a guest request.
HRESULT SetMixBinVolumes(XTL::X_DSMixBinState* pState,
                         const XTL::X_DSMIXBINS* pMixBins)
{
    cxbx::audio::MixBinVolumePair pairs[X_DSMIXBIN_ASSIGNMENT_MAX];
    DWORD count = 0;
    if(!ReadMixBins(pMixBins, pairs, count))
    {
        return DSERR_INVALIDPARAM;
    }

    cxbx::audio::SetMixBinVolumes(*pState, pairs, count);
    return DS_OK;
}

// A 3D host buffer cannot also use CTRLPAN. Accept the virtualizer only
// when the device supplies the interface and accepts a head-relative source.
// Other drivers (and the null device) keep the ordinary pan-capable buffer.
bool CanSpatialize(DWORD flags, WORD channels)
{
    using namespace cxbx::audio;
    return channels == 1 && (flags & (VoiceCtrl3D | VoiceInternal3D | VoiceExternalData)) != 0 &&
           (flags & (VoiceMixIn | VoiceFxIn | VoiceFxIn2)) == 0;
}

// Puts a host buffer in the state of the Xbox voice it plays: the volume and
// the pan of its mixbins (straight to the speakers, or through the mix-in
// buffer it plays into) and the rate of its pitch.
void ApplyVoiceState(XTL::IDirectSoundBuffer* pHostBuffer,
                     const XTL::X_DSMixBinState& state, WORD hostChannels)
{
    if(pHostBuffer == NULL || hostChannels == 0)
    {
        return;
    }

    std::int32_t lVolume = DSBVOLUME_MAX;
    std::int32_t lPan = 0;
    cxbx::audio::HostVoiceVolume(state, hostChannels, lVolume, lPan);
    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio) &&
       (state.spatial.changes || (state.output && state.output->spatial.changes)))
    {
        printf("AUDIO| spatial buffer=%p volume=%d pan=%d pitch=%d distance=%d cone=%d routed=%u\n",
               pHostBuffer, lVolume, lPan, cxbx::audio::EffectivePitch(state),
               state.spatial.distance, state.spatial.cone, state.output != nullptr ? 1u : 0u);
    }
    pHostBuffer->SetVolume(lVolume);
    XTL::IDirectSound3DBuffer* control = nullptr;
    if(FAILED(pHostBuffer->SetPan(lPan)) && CanSpatialize(state.flags, hostChannels) &&
       SUCCEEDED(pHostBuffer->QueryInterface(XTL::IID_IDirectSound3DBuffer,
                                             reinterpret_cast<void**>(&control))))
    {
        // The guest already controls distance and Doppler. Send a direction
        // at unit distance and no velocity to avoid applying either twice.
        const auto position = cxbx::audio::HostVoiceDirection(state, lPan);
        control->SetPosition(position.x, position.y, position.z, DS3D_IMMEDIATE);
        control->Release();
    }
    pHostBuffer->SetFrequency(PitchToFrequency(cxbx::audio::EffectivePitch(state)));
}

// IDirectSoundBuffer::GetVoiceProperties and the stream one. The hardware
// reports these in 1/64 dB steps. Keep the calculator components separate
// from the title's mixbin assignments.
void ReadVoiceProperties(const XTL::X_DSMixBinState& state,
                         XTL::X_DSVOICEPROPS* pVoiceProperties)
{
    const cxbx::audio::VoiceProperties properties = cxbx::audio::ReadVoiceProperties(state);
    std::memset(pVoiceProperties, 0, sizeof(*pVoiceProperties));
    pVoiceProperties->dwMixBinCount = properties.mixBinCount;
    for(DWORD i = 0; i < X_DSMIXBIN_ASSIGNMENT_MAX; ++i)
    {
        pVoiceProperties->MixBinVolumePairs[i].dwMixBin = properties.mixBinVolumePairs[i].mixBin;
        pVoiceProperties->MixBinVolumePairs[i].lVolume = properties.mixBinVolumePairs[i].volume;
    }

    pVoiceProperties->lPitch = properties.pitch;
    if(state.useSpatial)
    {
        pVoiceProperties->l3DDistanceVolume = state.spatial.distance;
        pVoiceProperties->l3DConeVolume = state.spatial.cone;
        pVoiceProperties->l3DDopplerPitch = state.spatial.doppler;
        pVoiceProperties->lI3DL2DirectVolume = state.spatial.direct;
        pVoiceProperties->lI3DL2RoomVolume = state.spatial.room;
    }
}
// CMcpxVoiceClient::ConnectVoice and DisconnectVoice: the voice joins, or
// leaves, the list of the buffer it plays into.
static void ConnectVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_CDirectSoundBuffer* pOutput)
{
    pRoute->Next = pOutput->EmuSources;
    pOutput->EmuSources = pRoute;
}

void DisconnectVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_CDirectSoundBuffer* pOutput)
{
    XTL::X_DSRoutedVoice** ppLink = &pOutput->EmuSources;
    while(*ppLink != NULL)
    {
        if(*ppLink == pRoute)
        {
            *ppLink = pRoute->Next;
            break;
        }

        ppLink = &((*ppLink)->Next);
    }
}

void RouteVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_DSMixBinState* pState,
                XTL::X_CDirectSoundBuffer* pPrevious, XTL::X_CDirectSoundBuffer* pOutput)
{
    if(pPrevious == pOutput)
    {
        return;
    }

    if(pPrevious != NULL)
    {
        DisconnectVoice(pRoute, pPrevious);
    }

    cxbx::audio::SetOutputBuffer(*pState, pOutput != NULL ? &pOutput->EmuMixBins : NULL);
    if(pOutput != NULL)
    {
        ConnectVoice(pRoute, pOutput);
    }
}
} // namespace cxbx::dsound
