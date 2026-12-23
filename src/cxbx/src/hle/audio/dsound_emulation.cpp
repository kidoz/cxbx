// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->dsound_emulation.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#define _CXBXKRNL_INTERNAL
#define _XBOXKRNL_LOCAL_

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
};

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "core/dsound_voice_model.h"
#include "core/pcm_converter.h"
#include "core/xbox_adpcm_decoder.h"
#include "core/trace.h"
#include "emulation_window_access.h"

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "dsound_emulation.h"
#include "dsound_null_host.h"

// A guest can reuse its descriptor array or close its event handles once
// registration returns. Keep independent references across host resizes.
struct BufferNotifications
{
    std::unique_ptr<DSBPOSITIONNOTIFY[]> entries;
    DWORD count = 0;

    ~BufferNotifications()
    {
        for(DWORD i = 0; i < count; ++i)
        {
            CloseHandle(entries[i].hEventNotify);
        }
    }
};
};

#include "runtime_resource_ids.gen.h"
#include "static_buffer_upload.h"

#include <process.h>
#include <clocale>

// ******************************************************************
// * Static Variable(s)
// ******************************************************************
static XTL::LPDIRECTSOUND8 g_pDSound8 = NULL;
static std::atomic_bool g_virtualizationUnavailable = false;

static void EmuBufferUnlockPrevious(XTL::IDirectSoundBuffer* pBuffer);

namespace
{
constexpr DWORD kStreamBufferMinimumBytes = 64 * 1024;
constexpr DWORD kStreamBufferMaximumBytes = 4 * 1024 * 1024;
constexpr DWORD kStreamMaximumPackets = 1024;
constexpr DWORD kXMediaPacketStatusPending = static_cast<DWORD>(E_PENDING);
constexpr DWORD kXMediaPacketStatusSuccess = static_cast<DWORD>(S_OK);
constexpr DWORD kXMediaPacketStatusFlushed = static_cast<DWORD>(E_ABORT);
constexpr DWORD kXMediaPacketStatusFailure = static_cast<DWORD>(E_FAIL);
constexpr DWORD kXmoStatusAcceptInput = 0x00000001;
constexpr DWORD kDsStreamStatusPlaying = 0x00010000;
constexpr DWORD kDsStreamStatusPaused = 0x00020000;
constexpr DWORD kDsStreamStatusStarved = 0x00040000;
constexpr DWORD kDsStreamPauseResume = 0;
constexpr DWORD kDsStreamPausePause = 1;
constexpr DWORD kDsStreamPauseSynchPlayback = 2;
constexpr DWORD kDsStreamPauseNoActivate = 3;
constexpr DWORD kStaticBufferWaveFormatCapacity = 64;
constexpr WORD kWaveFormatXboxAdpcm = 0x0069;
constexpr DWORD kDsoundNotificationLimit = 1024;
// IDirectSoundBuffer::Play flags of the Xbox, by value; the host has
// DSBPLAY_LOOPING only.
constexpr DWORD kXbPlayFromStart = 0x00000002;
constexpr DWORD kXbPlaySynchPlayback = 0x00000004;

struct StreamPacket
{
    DWORD TraceId;
    LPDWORD CompletedSize;
    LPDWORD Status;
    HANDLE CompletionEvent;
    LPVOID Context;
    DWORD Size;
    uint64_t EndPosition;
};
} // namespace

static bool CacheStaticBufferFormat(XTL::X_CDirectSoundBuffer* buffer,
                                    const WAVEFORMATEX* format)
{
    if(buffer == NULL || format == NULL ||
       IsBadReadPtr(format, sizeof(WAVEFORMATEX)))
    {
        return false;
    }

    const DWORD formatBytes = sizeof(WAVEFORMATEX) + format->cbSize;
    if(formatBytes > kStaticBufferWaveFormatCapacity ||
       IsBadReadPtr(format, formatBytes))
    {
        return false;
    }

    std::memcpy(buffer->EmuWaveFormat, format, formatBytes);
    buffer->EmuWaveFormatBytes = formatBytes;
    return true;
}

static bool ConfigureAdpcmHostFormat(const WAVEFORMATEX* guestFormat,
                                     WAVEFORMATEX& hostFormat)
{
    if(guestFormat == NULL || guestFormat->wFormatTag != kWaveFormatXboxAdpcm)
    {
        return false;
    }

    const auto blockBytes = cxbx::audio::XboxAdpcmEncodedBlockBytes(guestFormat->nChannels);
    if(blockBytes == 0 || guestFormat->nBlockAlign != blockBytes)
    {
        return false;
    }

    hostFormat = {};
    hostFormat.wFormatTag = WAVE_FORMAT_PCM;
    hostFormat.nChannels = guestFormat->nChannels;
    hostFormat.nSamplesPerSec = guestFormat->nSamplesPerSec;
    hostFormat.wBitsPerSample = 16;
    hostFormat.nBlockAlign = hostFormat.nChannels * static_cast<WORD>(sizeof(std::int16_t));
    hostFormat.nAvgBytesPerSec = hostFormat.nSamplesPerSec * hostFormat.nBlockAlign;
    return true;
}

namespace
{
SRWLOCK g_StaticXboxAdpcmBufferListLock = SRWLOCK_INIT;
XTL::X_CDirectSoundBuffer* g_StaticXboxAdpcmBuffers = NULL;

const WAVEFORMATEX* GetStaticBufferFormat(
    const XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL ||
       buffer->EmuWaveFormatBytes < sizeof(WAVEFORMATEX))
    {
        return NULL;
    }
    return reinterpret_cast<const WAVEFORMATEX*>(buffer->EmuWaveFormat);
}

bool IsStaticXboxAdpcmBuffer(const XTL::X_CDirectSoundBuffer* buffer)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    return format != NULL && format->wFormatTag == kWaveFormatXboxAdpcm;
}

void RegisterStaticXboxAdpcmBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL || buffer->EmuXboxAdpcmRegistered)
    {
        return;
    }

    AcquireSRWLockExclusive(&g_StaticXboxAdpcmBufferListLock);
    if(!buffer->EmuXboxAdpcmRegistered)
    {
        buffer->EmuXboxAdpcmNext = g_StaticXboxAdpcmBuffers;
        g_StaticXboxAdpcmBuffers = buffer;
        buffer->EmuXboxAdpcmRegistered = TRUE;
    }
    ReleaseSRWLockExclusive(&g_StaticXboxAdpcmBufferListLock);
}

void UnregisterStaticXboxAdpcmBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL || !buffer->EmuXboxAdpcmRegistered)
    {
        return;
    }

    AcquireSRWLockExclusive(&g_StaticXboxAdpcmBufferListLock);
    XTL::X_CDirectSoundBuffer** link = &g_StaticXboxAdpcmBuffers;
    while(*link != NULL && *link != buffer)
    {
        link = &(*link)->EmuXboxAdpcmNext;
    }
    if(*link == buffer)
    {
        *link = buffer->EmuXboxAdpcmNext;
    }
    buffer->EmuXboxAdpcmNext = NULL;
    buffer->EmuXboxAdpcmRegistered = FALSE;
    ReleaseSRWLockExclusive(&g_StaticXboxAdpcmBufferListLock);
}

void ReleaseStaticXboxAdpcmState(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL)
    {
        return;
    }

    UnregisterStaticXboxAdpcmBuffer(buffer);
    delete[] buffer->EmuXboxAdpcmBuffer;
    delete[] buffer->EmuXboxAdpcmDecodedBuffer;
    buffer->EmuXboxAdpcmBuffer = NULL;
    buffer->EmuXboxAdpcmDecodedBuffer = NULL;
    buffer->EmuGuestBufferBytes = 0;
    buffer->EmuXboxAdpcmPlayStart = 0;
    buffer->EmuXboxAdpcmPlayBytes = 0;
    buffer->EmuXboxAdpcmDirty = FALSE;
}

bool AllocateStaticXboxAdpcmState(
    DWORD guestBytes, WORD channels,
    std::unique_ptr<std::uint8_t[]>& encodedBuffer,
    std::unique_ptr<std::uint8_t[]>& decodedBuffer)
{
    const std::size_t decodedBytes =
        cxbx::audio::XboxAdpcmDecodedBytes(guestBytes, channels);
    if(decodedBytes == 0 || decodedBytes > MAXDWORD)
    {
        return false;
    }

    encodedBuffer.reset(new(std::nothrow) std::uint8_t[guestBytes]());
    decodedBuffer.reset(new(std::nothrow) std::uint8_t[decodedBytes]);
    return encodedBuffer != NULL && decodedBuffer != NULL;
}

void InstallStaticXboxAdpcmState(
    XTL::X_CDirectSoundBuffer* buffer, DWORD guestBytes,
    std::unique_ptr<std::uint8_t[]> encodedBuffer,
    std::unique_ptr<std::uint8_t[]> decodedBuffer, bool dirty)
{
    ReleaseStaticXboxAdpcmState(buffer);
    buffer->EmuGuestBufferBytes = guestBytes;
    buffer->EmuXboxAdpcmPlayBytes = guestBytes;
    buffer->EmuXboxAdpcmBuffer = encodedBuffer.release();
    buffer->EmuXboxAdpcmDecodedBuffer = decodedBuffer.release();
    buffer->EmuXboxAdpcmDirty = dirty ? TRUE : FALSE;
    RegisterStaticXboxAdpcmBuffer(buffer);
}

using cxbx::audio::UploadPcmRegion;

HRESULT UploadStaticXboxAdpcmRegion(XTL::X_CDirectSoundBuffer* buffer,
                                    XTL::IDirectSoundBuffer* host,
                                    DWORD start, DWORD length, DWORD hostBytes)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    if(format == NULL || format->wFormatTag != kWaveFormatXboxAdpcm ||
       host == NULL ||
       buffer->EmuXboxAdpcmBuffer == NULL ||
       buffer->EmuXboxAdpcmDecodedBuffer == NULL)
    {
        return DSERR_INVALIDCALL;
    }

    if(start > buffer->EmuGuestBufferBytes || length > buffer->EmuGuestBufferBytes - start ||
       hostBytes == 0 || cxbx::audio::XboxAdpcmDecodedBytes(length, format->nChannels) != hostBytes)
    {
        return DSERR_INVALIDPARAM;
    }

    if(!cxbx::audio::DecodeXboxAdpcm(
           buffer->EmuXboxAdpcmBuffer + start, length,
           format->nChannels, buffer->EmuXboxAdpcmDecodedBuffer,
           hostBytes))
    {
        return DSERR_BADFORMAT;
    }

    EmuBufferUnlockPrevious(host);
    return UploadPcmRegion(host, buffer->EmuXboxAdpcmDecodedBuffer, hostBytes);
}

// Streaming voices refill their guest-owned ring directly between cursor
// polls. Mirror the next complete quarter beyond the host write cursor,
// once per crossing, without touching the part DirectSound is mixing.
void RefreshPcmRing(XTL::X_CDirectSoundBuffer* buffer, DWORD play, DWORD write)
{
    const DWORD size = buffer->EmuBufferBytes;
    const auto* format = GetStaticBufferFormat(buffer);
    if(!buffer->EmuPcmBank || size >= buffer->EmuPcmBankBytes || size == 0 ||
       buffer->EmuPcmPlayStart > buffer->EmuPcmBankBytes - size ||
       !format || format->wFormatTag != WAVE_FORMAT_PCM || !format->nBlockAlign ||
       size % (4 * format->nBlockAlign) != 0 || play >= size || write >= size)
    {
        return;
    }
    const DWORD chunk = size / 4;
    const DWORD ahead = chunk - write % chunk;
    const DWORD offset = (write + ahead) % size;
    if(offset == buffer->EmuPcmRefreshOffset || ahead + chunk > (play + size - write) % size)
    {
        return;
    }
    DWORD status = 0;
    auto* host = buffer->EmuDirectSoundBuffer8;
    if(FAILED(host->GetStatus(&status)) || !(status & DSBSTATUS_LOOPING))
    {
        return;
    }
    const BYTE* data = buffer->EmuPcmBank + buffer->EmuPcmPlayStart + offset;
    if(!IsBadReadPtr(data, chunk) && SUCCEEDED(UploadPcmRegion(host, data, chunk, offset)))
    {
        buffer->EmuPcmRefreshOffset = offset;
    }
}

HRESULT CommitStaticXboxAdpcmBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL || !buffer->EmuXboxAdpcmDirty)
    {
        return DS_OK;
    }

    const HRESULT result = UploadStaticXboxAdpcmRegion(
        buffer, buffer->EmuDirectSoundBuffer8, buffer->EmuXboxAdpcmPlayStart,
        buffer->EmuXboxAdpcmPlayBytes, buffer->EmuBufferBytes);
    if(SUCCEEDED(result))
    {
        buffer->EmuXboxAdpcmDirty = FALSE;
    }
    return result;
}

DWORD StaticXboxAdpcmGuestToHostPosition(
    const XTL::X_CDirectSoundBuffer* buffer, DWORD guestPosition)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    if(format == NULL || buffer->EmuXboxAdpcmPlayBytes == 0)
    {
        return guestPosition;
    }

    const DWORD wrappedPosition =
        guestPosition % buffer->EmuXboxAdpcmPlayBytes;
    return static_cast<DWORD>(cxbx::audio::XboxAdpcmGuestToPcmBytes(
        wrappedPosition, format->nChannels));
}

DWORD StaticXboxAdpcmHostToGuestPosition(
    const XTL::X_CDirectSoundBuffer* buffer, DWORD hostPosition)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    if(format == NULL || buffer->EmuXboxAdpcmPlayBytes == 0)
    {
        return hostPosition;
    }

    const std::size_t decodedBytes = cxbx::audio::XboxAdpcmDecodedBytes(
        buffer->EmuXboxAdpcmPlayBytes, format->nChannels);
    if(decodedBytes == 0)
    {
        return 0;
    }

    const std::size_t wrappedPosition = hostPosition % decodedBytes;
    return static_cast<DWORD>(cxbx::audio::XboxAdpcmPcmToGuestBytes(
        wrappedPosition, format->nChannels));
}
} // namespace

struct XTL::X_DSoundStreamState
{
    DWORD TraceGeneration;
    DWORD TraceSequence;
    X_CDirectSoundStream* Owner;
    IDirectSoundBuffer* HostBuffer;
    WAVEFORMATEX Format;
    WAVEFORMATEX HostFormat;
    X_LPFNXMEDIAOBJECTCALLBACK Callback;
    LPVOID CallbackContext;
    StreamPacket* Packets;
    DWORD PacketCapacity;
    DWORD PacketHead;
    DWORD PacketCount;
    DWORD BufferBytes;
    DWORD LastPlayCursor;
    uint64_t PlayedBytes;
    uint64_t WrittenBytes;
    bool Playing;
    bool Paused;
    bool Synchronized;
    bool DownmixPcmToStereo;
    PTP_TIMER CompletionTimer;
    CRITICAL_SECTION Lock;
    X_DSoundStreamState* Next;
};

namespace
{
// Xbox flags the buffer paths read by value: DSBCAPS_CTRL3D (which
// DSSTREAMCAPS_CTRL3D shares) and DSBCAPS_MIXIN.
constexpr DWORD kXbVoiceCtrl3D = 0x00000010;
constexpr DWORD kXbVoiceMixin = 0x00002000;
// Buffer flags for which CDirectSoundBufferSettings::Initialize drops the
// descriptor's mix bins: DSBCAPS_CTRL3D, LOCDEFER, FXIN and FXIN2.
constexpr DWORD kXbBufferLocDefer = 0x00040000;
constexpr DWORD kXbBufferFxIn = 0x00080000;
constexpr DWORD kXbBufferFxIn2 = 0x00100000;
constexpr DWORD kXbBufferDefaultMixBins = kXbVoiceCtrl3D | kXbBufferLocDefer |
                                          kXbBufferFxIn | kXbBufferFxIn2;
constexpr WORD kWaveFormatExtensible = 0xFFFE;

// The rate, in samples a second, a voice plays at. Pitch is absolute -- 4096
// to the octave whatever the format's rate -- and host DirectSound takes
// 100 to 100000 Hz.
DWORD PitchToFrequency(LONG lPitch)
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
bool ReadMixBins(const XTL::X_DSMIXBINS* pMixBins,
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
        const DWORD dwChannelMask =
            *reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(pWaveFormat) + 20);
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

HRESULT CreateVoiceBuffer(const XTL::DSBUFFERDESC& descriptor, DWORD flags,
                          XTL::IDirectSoundBuffer** buffer)
{
    if(!g_virtualizationUnavailable && descriptor.lpwfxFormat && CanSpatialize(flags, descriptor.lpwfxFormat->nChannels))
    {
        auto spatial = descriptor;
        spatial.dwFlags &= ~DSBCAPS_CTRLPAN;
        spatial.dwFlags |= DSBCAPS_CTRL3D | DSBCAPS_LOCSOFTWARE;
        spatial.guid3DAlgorithm = XTL::DS3DALG_HRTF_FULL;
        XTL::IDirectSoundBuffer* candidate = nullptr;
        const HRESULT result = g_pDSound8->CreateSoundBuffer(&spatial, &candidate, nullptr);
        XTL::IDirectSound3DBuffer* control = nullptr;
        bool ready = false;
        if(result == DS_OK && candidate != nullptr &&
           SUCCEEDED(candidate->QueryInterface(XTL::IID_IDirectSound3DBuffer,
                                               reinterpret_cast<void**>(&control))))
        {
            ready = SUCCEEDED(control->SetMode(DS3DMODE_HEADRELATIVE, DS3D_IMMEDIATE)) &&
                    SUCCEEDED(control->SetPosition(0, 0, 1, DS3D_IMMEDIATE));
            control->Release();
        }
        if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
        {
            printf("AUDIO| spatial-backend mode=%s create=0x%08lX\n",
                   ready ? "hrtf" : "pan", static_cast<DWORD>(result));
        }
        if(result == DS_NO_VIRTUALIZATION)
        {
            // Avoid allocating two buffers for every sound on this device.
            g_virtualizationUnavailable = true;
        }
        if(ready)
        {
            *buffer = candidate;
            return DS_OK;
        }
        if(candidate != nullptr)
        {
            candidate->Release();
        }
    }
    return g_pDSound8->CreateSoundBuffer(&descriptor, buffer, nullptr);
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

HRESULT SetHostNotifications(XTL::IDirectSoundBuffer* host, DWORD count, const XTL::DSBPOSITIONNOTIFY* entries)
{
    XTL::IDirectSoundNotify* notify = nullptr;
    HRESULT result = host->QueryInterface(XTL::IID_IDirectSoundNotify, reinterpret_cast<void**>(&notify));
    if(SUCCEEDED(result))
    {
        result = notify->SetNotificationPositions(count, entries);
        notify->Release();
    }
    return result;
}

HRESULT RestoreNotifications(XTL::IDirectSoundBuffer* host, const XTL::BufferNotifications& saved, DWORD size)
{
    // Marks outside a shorter region remain registered on the voice. They
    // become active again when a later region includes their offset.
    auto active = std::unique_ptr<XTL::DSBPOSITIONNOTIFY[]>(new(std::nothrow) XTL::DSBPOSITIONNOTIFY[saved.count]);
    if(!active)
    {
        return E_OUTOFMEMORY;
    }
    DWORD count = 0;
    for(DWORD i = 0; i < saved.count; ++i)
    {
        const auto& entry = saved.entries[i];
        if(entry.dwOffset == DSBPN_OFFSETSTOP || entry.dwOffset < size)
        {
            active[count++] = entry;
        }
    }
    return count == 0 ? DS_OK : SetHostNotifications(host, count, active.get());
}

template <typename Upload>
HRESULT ReplaceStaticVoice(XTL::X_CDirectSoundBuffer& voice, const XTL::DSBUFFERDESC& descriptor,
                           WORD channels, Upload upload)
{
    XTL::IDirectSoundBuffer* candidate = nullptr;
    HRESULT result = CreateVoiceBuffer(descriptor, voice.EmuMixBins.flags, &candidate);
    if(FAILED(result))
    {
        return result;
    }
    const auto release = [](XTL::IDirectSoundBuffer* buffer)
    { buffer->Release(); };
    std::unique_ptr<XTL::IDirectSoundBuffer, decltype(release)> replacement(candidate, release);
    result = upload(candidate);
    if(SUCCEEDED(result) && voice.EmuNotifications)
    {
        result = RestoreNotifications(candidate, *voice.EmuNotifications, descriptor.dwBufferBytes);
    }
    if(FAILED(result))
    {
        return result;
    }
    ApplyVoiceState(candidate, voice.EmuMixBins, channels);
    if(auto* previous = voice.EmuDirectSoundBuffer8)
    {
        EmuBufferUnlockPrevious(previous);
        previous->Release();
    }
    voice.EmuDirectSoundBuffer8 = replacement.release();
    voice.EmuBufferBytes = descriptor.dwBufferBytes;
    return DS_OK;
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
} // namespace

namespace
{
SRWLOCK g_DSoundStreamListLock = SRWLOCK_INIT;
XTL::X_DSoundStreamState* g_DSoundStreams = NULL;

// Registry of HLE-created static buffers. Audio wrappers only accept object
// pointers that come from this registry instead of trusting a guest pointer.
SRWLOCK g_DSoundBufferListLock = SRWLOCK_INIT;
XTL::X_CDirectSoundBuffer* g_DSoundBuffers = NULL;

// Restore the guest FS only after host resources and locks have unwound.
class HostAudioScope final
{
  public:
    HostAudioScope() noexcept
    {
        EmuSwapFS();
    }

    ~HostAudioScope() noexcept
    {
        EmuSwapFS();
    }

    HostAudioScope(const HostAudioScope&) = delete;
    HostAudioScope& operator=(const HostAudioScope&) = delete;
};

// Serializes the cross-voice routing graph (EmuSources, EmuRoute,
// VoiceSettings::output) and the per-voice settings that drive it. Lock order:
// routing lock -> stream list / buffer list -> stream state lock.
// Hold it from static buffer lookup through the last access. Final release
// removes and deletes the wrapper under the same lock.
class RoutingLock final
{
  public:
    RoutingLock() noexcept
    {
        AcquireSRWLockExclusive(&g_DSoundVoiceRoutingLock);
    }

    ~RoutingLock() noexcept
    {
        ReleaseSRWLockExclusive(&g_DSoundVoiceRoutingLock);
    }

    RoutingLock(const RoutingLock&) = delete;
    RoutingLock& operator=(const RoutingLock&) = delete;

  private:
    static SRWLOCK g_DSoundVoiceRoutingLock;
};

SRWLOCK RoutingLock::g_DSoundVoiceRoutingLock = SRWLOCK_INIT;

void RegisterBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL)
    {
        return;
    }

    AcquireSRWLockExclusive(&g_DSoundBufferListLock);
    buffer->EmuRegistryNext = g_DSoundBuffers;
    g_DSoundBuffers = buffer;
    ReleaseSRWLockExclusive(&g_DSoundBufferListLock);
}

void UnregisterBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL)
    {
        return;
    }

    AcquireSRWLockExclusive(&g_DSoundBufferListLock);
    XTL::X_CDirectSoundBuffer** link = &g_DSoundBuffers;
    while(*link != NULL)
    {
        if(*link == buffer)
        {
            *link = buffer->EmuRegistryNext;
            buffer->EmuRegistryNext = NULL;
            break;
        }
        link = &((*link)->EmuRegistryNext);
    }
    ReleaseSRWLockExclusive(&g_DSoundBufferListLock);
}

XTL::X_CDirectSoundBuffer* ResolveBuffer(const void* bufferPointer)
{
    if(bufferPointer == NULL)
    {
        return NULL;
    }

    XTL::X_CDirectSoundBuffer* result = NULL;
    AcquireSRWLockShared(&g_DSoundBufferListLock);
    for(XTL::X_CDirectSoundBuffer* buffer = g_DSoundBuffers; buffer != NULL;
        buffer = buffer->EmuRegistryNext)
    {
        if(buffer == bufferPointer)
        {
            result = buffer;
            break;
        }
    }
    ReleaseSRWLockShared(&g_DSoundBufferListLock);
    return result;
}

// Whether the device just made plays: a buffer of silence is started and
// stopped at once. On a host whose audio endpoint is gone the device and
// its buffers are made without complaint, and playing them is what fails.
HRESULT StartDirectSoundSilence(XTL::LPDIRECTSOUND8 device)
{
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 1;
    format.nSamplesPerSec = 48000;
    format.wBitsPerSample = 16;
    format.nBlockAlign = 2;
    format.nAvgBytesPerSec = 48000 * 2;

    // With the flags of the buffers made here, and ten milliseconds long.
    XTL::DSBUFFERDESC descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    descriptor.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                         DSBCAPS_CTRLPOSITIONNOTIFY | DSBCAPS_GETCURRENTPOSITION2 |
                         DSBCAPS_GLOBALFOCUS;
    static constexpr BYTE silence[960]{};
    descriptor.dwBufferBytes = sizeof(silence);
    descriptor.lpwfxFormat = &format;

    XTL::IDirectSoundBuffer* pSilence = NULL;
    HRESULT result = device->CreateSoundBuffer(&descriptor, &pSilence, NULL);
    if(FAILED(result) || pSilence == NULL)
    {
        return FAILED(result) ? result : static_cast<HRESULT>(E_FAIL);
    }

    result = UploadPcmRegion(pSilence, silence, sizeof(silence));
    if(SUCCEEDED(result))
    {
        result = pSilence->Play(0, 0, 0);
        if(SUCCEEDED(result))
            result = pSilence->Stop();
    }
    pSilence->Release();
    return result;
}

// Endpoint activation can block inside the Windows audio service indefinitely.
// Keep the candidate private until it has passed the playback check. A late
// completion must release its device without touching the guest's replacement.
struct DirectSoundOpen
{
    HWND window = nullptr;
    XTL::LPDIRECTSOUND8 device = nullptr;
    HRESULT result = E_FAIL;
    std::atomic_uint owners{ 2 };

    void Release()
    {
        if(owners.fetch_sub(1) == 1)
        {
            if(device != nullptr)
            {
                device->Release();
            }
            delete this;
        }
    }
};

static std::atomic_bool g_openingDirectSound = false;

unsigned __stdcall OpenDirectSoundWorker(void* context)
{
    auto* open = static_cast<DirectSoundOpen*>(context);
    open->result = DirectSoundCreate8(nullptr, &open->device, nullptr);
    if(SUCCEEDED(open->result) && open->device != nullptr)
    {
        open->result = open->device->SetCooperativeLevel(open->window, DSSCL_PRIORITY);
        if(SUCCEEDED(open->result))
        {
            open->result = StartDirectSoundSilence(open->device);
        }
    }
    open->Release();
    g_openingDirectSound = false;
    return 0;
}

HRESULT TryOpenDirectSound()
{
    if(g_openingDirectSound.exchange(true))
    {
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    auto* open = new(std::nothrow) DirectSoundOpen;
    if(open == nullptr)
    {
        g_openingDirectSound = false;
        return DSERR_OUTOFMEMORY;
    }
    open->window = static_cast<HWND>(cxbx::platform::GetEmulationWindow());
    HANDLE worker = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, OpenDirectSoundWorker, open, 0, nullptr));
    if(worker == nullptr)
    {
        delete open;
        g_openingDirectSound = false;
        return E_FAIL;
    }
    const DWORD wait = WaitForSingleObject(worker, 3000);
    CloseHandle(worker);
    HRESULT result = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    if(wait == WAIT_OBJECT_0)
    {
        result = open->result;
        if(SUCCEEDED(result))
        {
            g_pDSound8 = std::exchange(open->device, nullptr);
        }
    }
    open->Release();
    return result;
}

HRESULT EnsureDirectSoundDevice()
{
    if(g_pDSound8 != NULL)
    {
        return DS_OK;
    }

    g_virtualizationUnavailable = false;
    const HRESULT result = TryOpenDirectSound();

    if(SUCCEEDED(result) && g_pDSound8 != NULL)
    {
        return result;
    }

    // A host that cannot play sound: a title's audio logic must still run.
    // The device is replaced by one whose buffers are silent and keep time;
    // it lasts until the title lets the device go, and the next one made is
    // the host's again if the host can play by then.
    g_virtualizationUnavailable = true;
    g_pDSound8 = XTL::CreateNullHostDevice();
    if(g_pDSound8 == NULL)
    {
        return DSERR_OUTOFMEMORY;
    }

    static bool s_NotifiedSilentAudio = false;
    if(!s_NotifiedSilentAudio)
    {
        s_NotifiedSilentAudio = true;
        printf("EmuDSound: the host cannot play sound (0x%.08lX); sounds are not played\n",
               static_cast<unsigned long>(result));
    }

    return DS_OK;
}

void RegisterStream(XTL::X_DSoundStreamState* state)
{
    AcquireSRWLockExclusive(&g_DSoundStreamListLock);
    state->Next = g_DSoundStreams;
    g_DSoundStreams = state;
    ReleaseSRWLockExclusive(&g_DSoundStreamListLock);
}

void UnregisterStream(XTL::X_DSoundStreamState* state)
{
    AcquireSRWLockExclusive(&g_DSoundStreamListLock);

    XTL::X_DSoundStreamState** link = &g_DSoundStreams;
    while(*link != NULL)
    {
        if(*link == state)
        {
            *link = state->Next;
            break;
        }

        link = &((*link)->Next);
    }

    ReleaseSRWLockExclusive(&g_DSoundStreamListLock);
}

XTL::X_CDirectSoundStream* ResolveStream(const void* streamPointer)
{
    if(streamPointer == NULL)
    {
        return NULL;
    }

    const uintptr_t candidate = reinterpret_cast<uintptr_t>(streamPointer);
    XTL::X_CDirectSoundStream* result = NULL;

    AcquireSRWLockShared(&g_DSoundStreamListLock);
    for(XTL::X_DSoundStreamState* state = g_DSoundStreams; state != NULL; state = state->Next)
    {
        const uintptr_t base = reinterpret_cast<uintptr_t>(state->Owner);
        if(candidate >= base && candidate < base + sizeof(*state->Owner))
        {
            result = state->Owner;
            break;
        }
    }
    ReleaseSRWLockShared(&g_DSoundStreamListLock);

    return result;
}

// The mix-in buffer whose settings a voice plays into, null for none. Only a
// registered static buffer can be one.
XTL::X_CDirectSoundBuffer* OutputBufferOf(const XTL::X_DSMixBinState* pOutput)
{
    if(pOutput == NULL)
    {
        return NULL;
    }

    const uintptr_t address = reinterpret_cast<uintptr_t>(pOutput);
    const uintptr_t offset = offsetof(XTL::X_CDirectSoundBuffer, EmuMixBins);
    if(address < offset)
    {
        return NULL;
    }

    XTL::X_CDirectSoundBuffer* candidate =
        reinterpret_cast<XTL::X_CDirectSoundBuffer*>(address - offset);
    if(ResolveBuffer(candidate) != candidate || &candidate->EmuMixBins != pOutput)
    {
        return NULL;
    }
    return candidate;
}

// CMcpxVoiceClient::ConnectVoice and DisconnectVoice: the voice joins, or
// leaves, the list of the buffer it plays into.
void ConnectVoice(XTL::X_DSRoutedVoice* pRoute, XTL::X_CDirectSoundBuffer* pOutput)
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

// IDirectSoundBuffer::SetOutputBuffer and IDirectSoundStream::SetOutputBuffer
// for a voice whose link is `pRoute`. CDirectSoundVoice::SetOutputBuffer
// disconnects the voice from the buffer it played into, records the new one
// in its settings, and connects the voice to that one. Caller holds RoutingLock
// and has validated pOutput with ResolveBuffer.
void SetVoiceOutputBuffer(XTL::X_DSRoutedVoice* pRoute, XTL::X_DSMixBinState* pState,
                          XTL::X_CDirectSoundBuffer* pOutput)
{
    XTL::X_CDirectSoundBuffer* pPrevious = OutputBufferOf(pState->output);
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

void CALLBACK PollStreamPackets(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER);

HRESULT StartStreamPlaybackLocked(XTL::X_DSoundStreamState* state)
{
    if(state->PacketCount == 0)
    {
        return DS_OK;
    }

    // A producer can wait exclusively on status words or events. Only those
    // streams can use a host worker. Guest callbacks require a guest FS.
    if(!state->Callback && !state->CompletionTimer)
    {
        state->CompletionTimer = CreateThreadpoolTimer(PollStreamPackets, state, nullptr);
        if(!state->CompletionTimer)
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }
    }

    DWORD playCursor = 0;
    DWORD writeCursor = 0;
    state->HostBuffer->GetCurrentPosition(&playCursor, &writeCursor);
    state->LastPlayCursor = playCursor;

    const HRESULT result = state->HostBuffer->Play(0, 0, DSBPLAY_LOOPING);
    state->Playing = SUCCEEDED(result);
    if(state->Playing && state->CompletionTimer)
    {
        constexpr DWORD pollMs = 5;
        FILETIME now{};
        SetThreadpoolTimer(state->CompletionTimer, &now, pollMs, 0);
    }
    return result;
}

void ClearStreamBuffer(XTL::X_DSoundStreamState* state)
{
    LPVOID first = NULL;
    LPVOID second = NULL;
    DWORD firstSize = 0;
    DWORD secondSize = 0;

    const HRESULT result = state->HostBuffer->Lock(
        0, state->BufferBytes, &first, &firstSize, &second, &secondSize, DSBLOCK_ENTIREBUFFER);
    if(FAILED(result))
    {
        return;
    }

    const int silence = state->HostFormat.wBitsPerSample == 8 ? 0x80 : 0x00;
    if(first != NULL)
    {
        std::memset(first, silence, firstSize);
    }
    if(second != NULL)
    {
        std::memset(second, silence, secondSize);
    }

    state->HostBuffer->Unlock(first, firstSize, second, secondSize);
}

void TraceStreamFinish(const XTL::X_DSoundStreamState* state,
                       const StreamPacket& packet, DWORD status) noexcept
{
    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
    {
        cxbx::trace::RecordDetail(cxbx::trace::Event::AudioFinish, state->TraceGeneration,
                                  packet.TraceId, packet.Size, status);
    }
}

// Serialize status and event delivery with other pumps and Flush. Only a
// guest callback needs to drop the lock to allow reentry.
void FinishStreamPacketLocked(XTL::X_DSoundStreamState* state, const StreamPacket& packet,
                              DWORD status, bool invokeCallbacks)
{
    if(packet.CompletedSize != NULL)
    {
        *packet.CompletedSize = status == kXMediaPacketStatusSuccess ? packet.Size : 0;
    }
    if(packet.Status != NULL)
    {
        *packet.Status = status;
    }

    TraceStreamFinish(state, packet, status);
    if(status == kXMediaPacketStatusSuccess &&
       cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
    {
        cxbx::trace::RecordBinary(cxbx::trace::Event::AudioPacketCompleted,
                                  packet.Size);
    }

    if(state->Callback != NULL && invokeCallbacks)
    {
        LeaveCriticalSection(&state->Lock);
        EmuSwapFS();
        state->Callback(state->CallbackContext, packet.Context, status);
        EmuSwapFS();
        EnterCriticalSection(&state->Lock);
    }
    else if(packet.CompletionEvent != NULL)
    {
        SetEvent(packet.CompletionEvent);
    }
}

void ResetStoppedStream(XTL::X_DSoundStreamState* state)
{
    if(state->CompletionTimer)
    {
        SetThreadpoolTimer(state->CompletionTimer, nullptr, 0, 0);
    }
    state->HostBuffer->Stop();
    state->HostBuffer->SetCurrentPosition(0);
    state->LastPlayCursor = 0;
    state->PlayedBytes = 0;
    state->WrittenBytes = 0;
    state->Playing = false;
    ClearStreamBuffer(state);
}

void PumpStream(XTL::X_DSoundStreamState* state)
{
    for(;;)
    {
        StreamPacket completed = {};
        bool hasCompletion = false;

        EnterCriticalSection(&state->Lock);

        if(state->Playing && !state->Paused)
        {
            DWORD playCursor = 0;
            DWORD writeCursor = 0;
            if(SUCCEEDED(state->HostBuffer->GetCurrentPosition(&playCursor, &writeCursor)))
            {
                const DWORD delta = playCursor >= state->LastPlayCursor
                                        ? playCursor - state->LastPlayCursor
                                        : state->BufferBytes - state->LastPlayCursor + playCursor;
                state->PlayedBytes += delta;
                state->LastPlayCursor = playCursor;
            }
        }

        if(state->PacketCount != 0)
        {
            StreamPacket& front = state->Packets[state->PacketHead];
            if(front.EndPosition <= state->PlayedBytes)
            {
                completed = front;
                state->PacketHead = (state->PacketHead + 1) % state->PacketCapacity;
                state->PacketCount--;
                hasCompletion = true;
            }
        }

        if(!hasCompletion && state->PacketCount == 0 && state->Playing && state->PlayedBytes >= state->WrittenBytes)
        {
            if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
            {
                cxbx::trace::RecordDetail(cxbx::trace::Event::AudioUnderrun, state->TraceGeneration,
                                          static_cast<DWORD>(state->PlayedBytes), 0, state->PacketCount);
                cxbx::trace::RecordBinary(
                    cxbx::trace::Event::AudioStarved,
                    static_cast<std::uint32_t>(state->PlayedBytes));
            }
            ResetStoppedStream(state);
        }

        if(hasCompletion)
        {
            FinishStreamPacketLocked(state, completed, kXMediaPacketStatusSuccess, true);
        }
        LeaveCriticalSection(&state->Lock);
        if(!hasCompletion)
        {
            break;
        }
    }
}

void CALLBACK PollStreamPackets(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER)
{
    PumpStream(static_cast<XTL::X_DSoundStreamState*>(context));
}

void FlushStream(XTL::X_DSoundStreamState* state, bool invokeCallbacks)
{
    EnterCriticalSection(&state->Lock);
    while(state->PacketCount != 0)
    {
        const StreamPacket flushed = state->Packets[state->PacketHead];
        state->PacketHead = (state->PacketHead + 1) % state->PacketCapacity;
        state->PacketCount--;
        FinishStreamPacketLocked(state, flushed, kXMediaPacketStatusFlushed, invokeCallbacks);
    }
    ResetStoppedStream(state);
    state->Paused = false;
    state->Synchronized = false;
    LeaveCriticalSection(&state->Lock);
}

void DestroyStream(XTL::X_CDirectSoundStream* stream)
{
    XTL::X_DSoundStreamState* state = stream->EmuState;
    if(state == NULL)
    {
        delete stream;
        return;
    }

    // A stream on a mix-in buffer's list leaves it before it is freed.
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundBuffer* pOutput = OutputBufferOf(stream->EmuMixBins.output);
        if(pOutput != NULL)
        {
            DisconnectVoice(&stream->EmuRoute, pOutput);
        }
        stream->EmuMixBins.output = NULL;
        stream->EmuRoute.Next = NULL;
        UnregisterStream(state);
    }

    stream->EmuState = NULL;
    if(state->CompletionTimer)
    {
        SetThreadpoolTimer(state->CompletionTimer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(state->CompletionTimer, TRUE);
        CloseThreadpoolTimer(state->CompletionTimer);
        state->CompletionTimer = nullptr;
    }
    FlushStream(state, false);

    if(state->HostBuffer != NULL)
    {
        state->HostBuffer->Release();
    }

    DeleteCriticalSection(&state->Lock);
    delete[] state->Packets;
    delete state;
    delete stream;
}

ULONG ReleaseStreamReference(XTL::X_CDirectSoundStream* stream)
{
    const LONG count = InterlockedDecrement(&stream->EmuRefCount);
    if(count == 0)
    {
        DestroyStream(stream);
    }

    return count > 0 ? static_cast<ULONG>(count) : 0;
}

// A secondary DirectSound buffer has a fixed format. XACT creates a PCM
// stream and selects the wave bank format later, often while paused. Keep
// the old buffer until its replacement is ready and never reinterpret
// packets that are still in flight.
HRESULT ConfigureStreamBuffer(XTL::X_DSoundStreamState* state, DWORD flags,
                              const WAVEFORMATEX* format)
{
    if(state->PacketCount != 0)
    {
        return DSERR_INVALIDCALL;
    }
    if(format == nullptr || IsBadReadPtr(format, sizeof(*format)) ||
       format->cbSize > 256 || IsBadReadPtr(format, sizeof(*format) + format->cbSize))
    {
        return DSERR_INVALIDPARAM;
    }

    WAVEFORMATEX hostFormat = *format;
    const bool adpcm = format->wFormatTag == kWaveFormatXboxAdpcm;
    const bool downmix = format->wFormatTag == WAVE_FORMAT_PCM && format->nChannels > 2;
    if(adpcm)
    {
        if(!ConfigureAdpcmHostFormat(format, hostFormat))
        {
            return DSERR_BADFORMAT;
        }
    }
    else if(downmix)
    {
        if(format->wBitsPerSample != 16 ||
           !cxbx::audio::CanDownmixPcm16ToStereo(format->nChannels) ||
           format->nBlockAlign != format->nChannels * sizeof(int16_t))
        {
            return DSERR_BADFORMAT;
        }
        hostFormat.nChannels = 2;
        hostFormat.nBlockAlign = 2 * sizeof(int16_t);
        hostFormat.nAvgBytesPerSec = hostFormat.nSamplesPerSec * hostFormat.nBlockAlign;
        hostFormat.cbSize = 0;
    }

    // Size and wrap the ring in decoded units. Leave room for the same
    // packet queue when XACT switches to a lower sample rate.
    const DWORD alignment = adpcm ? cxbx::audio::XboxAdpcmDecodedBlockBytes(format->nChannels)
                                  : hostFormat.nBlockAlign;
    if(alignment == 0)
    {
        return DSERR_BADFORMAT;
    }
    uint64_t desiredBytes = static_cast<uint64_t>(hostFormat.nAvgBytesPerSec) * 2;
    desiredBytes = max(desiredBytes, kStreamBufferMinimumBytes);
    desiredBytes = max(desiredBytes, state->BufferBytes);
    desiredBytes = min(desiredBytes, kStreamBufferMaximumBytes);

    XTL::DSBUFFERDESC descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    descriptor.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                         DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS;
    descriptor.dwBufferBytes = static_cast<DWORD>(desiredBytes) / alignment * alignment;
    // Pass the full extension to DirectSound for unconverted formats.
    descriptor.lpwfxFormat = adpcm || downmix ? &hostFormat : const_cast<WAVEFORMATEX*>(format);
    XTL::IDirectSoundBuffer* replacement = nullptr;
    const HRESULT result = CreateVoiceBuffer(descriptor, flags, &replacement);
    if(FAILED(result))
    {
        return result;
    }

    if(state->HostBuffer != nullptr)
    {
        state->HostBuffer->Stop();
        state->HostBuffer->Release();
    }
    state->Format = *format;
    state->HostFormat = hostFormat;
    state->DownmixPcmToStereo = downmix;
    state->HostBuffer = replacement;
    state->BufferBytes = descriptor.dwBufferBytes;
    ResetStoppedStream(state);
    return DS_OK;
}

HRESULT CreateHostStream(const XTL::X_DSSTREAMDESC* descriptor, XTL::X_CDirectSoundStream** streamOut)
{
    if(streamOut == NULL || IsBadWritePtr(streamOut, sizeof(*streamOut)))
    {
        return E_INVALIDARG;
    }

    *streamOut = NULL;
    if(descriptor == NULL || IsBadReadPtr(descriptor, sizeof(*descriptor)) ||
       descriptor->lpwfxFormat == NULL ||
       IsBadReadPtr(descriptor->lpwfxFormat, sizeof(WAVEFORMATEX)))
    {
        return E_INVALIDARG;
    }

    HRESULT result = EnsureDirectSoundDevice();
    if(FAILED(result))
    {
        return result;
    }

    const DWORD packetCapacity = descriptor->dwMaxAttachedPackets == 0
                                     ? 1
                                     : descriptor->dwMaxAttachedPackets;
    if(packetCapacity > kStreamMaximumPackets)
    {
        return E_INVALIDARG;
    }

    XTL::X_CDirectSoundStream* stream = new(std::nothrow) XTL::X_CDirectSoundStream();
    XTL::X_DSoundStreamState* state = new(std::nothrow) XTL::X_DSoundStreamState();
    StreamPacket* packets = new(std::nothrow) StreamPacket[packetCapacity];
    if(stream == NULL || state == NULL || packets == NULL)
    {
        delete stream;
        delete state;
        delete[] packets;
        return E_OUTOFMEMORY;
    }

    std::memset(state, 0, sizeof(*state));
    std::memset(packets, 0, sizeof(*packets) * packetCapacity);

    // A generation names a stream lifetime even when its host address is reused.
    // Only creation needs a unique number. Packet IDs advance under the stream lock.
    static std::atomic<DWORD> nextGeneration{ 1 };
    state->TraceGeneration = nextGeneration.fetch_add(1, std::memory_order_relaxed);
    state->Owner = stream;
    state->Callback = descriptor->lpfnCallback;
    state->CallbackContext = descriptor->lpvContext;
    state->Packets = packets;
    state->PacketCapacity = packetCapacity;
    result = ConfigureStreamBuffer(state, descriptor->dwFlags, descriptor->lpwfxFormat);
    if(FAILED(result))
    {
        delete stream;
        delete state;
        delete[] packets;
        return result;
    }

    InitializeCriticalSection(&state->Lock);
    stream->EmuState = state;
    stream->EmuMixBins.flags = descriptor->dwFlags;
    stream->EmuMixBins.channels = state->Format.nChannels;
    stream->EmuMixBins.pitch = cxbx::audio::CalculatePitch(state->Format.nSamplesPerSec);
    stream->EmuMixBins.headroom = cxbx::audio::DefaultHeadroom(descriptor->dwFlags);
    AssignMixBins(&stream->EmuMixBins, descriptor->lpMixBins);
    ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
    RegisterStream(state);
    *streamOut = stream;

    if(state->DownmixPcmToStereo)
    {
        printf("EmuDSound: downmixing %u-channel PCM stream to stereo (%lu Hz)\n",
               state->Format.nChannels,
               state->Format.nSamplesPerSec);
    }

    return DS_OK;
}
} // namespace

HRESULT XTL::EmuDSoundSetVoiceMixBins(
    X_DSMixBinState* state, const X_DSMIXBINS* bins, bool volumesOnly)
{
    return volumesOnly ? SetMixBinVolumes(state, bins) : AssignMixBins(state, bins);
}

HRESULT XTL::EmuDSoundCreateHostBuffer(
    const WAVEFORMATEX* pFormat,
    const BYTE* pData,
    DWORD dwSize,
    IDirectSoundBuffer** ppBuffer)
{
    if(ppBuffer == NULL)
    {
        return E_POINTER;
    }
    *ppBuffer = NULL;
    if(pFormat == NULL || pData == NULL || dwSize == 0 ||
       pFormat->wFormatTag != WAVE_FORMAT_PCM)
    {
        return E_INVALIDARG;
    }

    HRESULT result = EnsureDirectSoundDevice();
    if(FAILED(result))
    {
        return result;
    }

    DSBUFFERDESC descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    descriptor.dwFlags = DWORD{DSBCAPS_CTRLVOLUME} | DWORD{DSBCAPS_CTRLFREQUENCY} |
                         DWORD{DSBCAPS_CTRLPAN} | DWORD{DSBCAPS_GETCURRENTPOSITION2} |
                         DWORD{DSBCAPS_GLOBALFOCUS};
    descriptor.dwBufferBytes = dwSize;
    descriptor.lpwfxFormat = const_cast<WAVEFORMATEX*>(pFormat);

    IDirectSoundBuffer* buffer = NULL;
    result = g_pDSound8->CreateSoundBuffer(&descriptor, &buffer, NULL);
    if(FAILED(result))
    {
        return result;
    }

    LPVOID first = NULL;
    LPVOID second = NULL;
    DWORD firstSize = 0;
    DWORD secondSize = 0;
    result = buffer->Lock(
        0, dwSize, &first, &firstSize, &second, &secondSize,
        DSBLOCK_ENTIREBUFFER);
    if(SUCCEEDED(result))
    {
        std::memcpy(first, pData, firstSize);
        if(second != NULL)
        {
            std::memcpy(second, pData + firstSize, secondSize);
        }
        result = buffer->Unlock(first, firstSize, second, secondSize);
    }
    if(FAILED(result))
    {
        buffer->Release();
        return result;
    }

    *ppBuffer = buffer;
    return DS_OK;
}

// ******************************************************************
// * EmuStatic Variable(s)
// ******************************************************************
XTL::X_CDirectSoundStream::_vtbl XTL::X_CDirectSoundStream::vtbl = {
    &XTL::EmuCDirectSoundStream_AddRef,        // 0x00 - AddRef
    &XTL::EmuCDirectSoundStream_Release,       // 0x04
    &XTL::EmuCDirectSoundStream_GetInfo,       // 0x08 - GetInfo
    &XTL::EmuCDirectSoundStream_GetStatus,     // 0x0C - GetStatus
    &XTL::EmuCDirectSoundStream_Process,       // 0x10 - Process
    &XTL::EmuCDirectSoundStream_Discontinuity, // 0x14 - Discontinuity
    &XTL::EmuCDirectSoundStream_Flush          // 0x18 - Flush
};

// ******************************************************************
// * func: EmuDirectSoundCreate
// ******************************************************************
HRESULT WINAPI XTL::EmuDirectSoundCreate(
    LPVOID pguidDeviceId,
    LPDIRECTSOUND8* ppDirectSound,
    LPUNKNOWN pUnknown)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuDirectSoundCreate\n"
               "(\n"
               "   pguidDeviceId             : 0x%.08X\n"
               "   ppDirectSound             : 0x%.08X\n"
               "   pUnknown                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pguidDeviceId, ppDirectSound, pUnknown);
    }
#endif

    // Xbox DirectSound is a process singleton. Hand back the existing host
    // device (AddRef'd) rather than leaking a second one -- XMV video decode
    // calls DirectSoundCreate every frame for A/V pacing, and a title that owns
    // the device must not have it clobbered/released out from under it.
    HRESULT hRet = DS_OK;

    if(ppDirectSound == NULL || IsBadWritePtr(ppDirectSound, sizeof(*ppDirectSound)))
    {
        EmuSwapFS(); // XBox FS
        return DSERR_INVALIDPARAM;
    }

    if(g_pDSound8 == NULL)
    {
        // The creation's reference is the title's.
        hRet = EnsureDirectSoundDevice();
    }
    else
    {
        g_pDSound8->AddRef();
    }

    *ppDirectSound = g_pDSound8;

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuDirectSoundCreateBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuDirectSoundCreateBuffer(
    X_DSBUFFERDESC* pdsbd,
    X_CDirectSoundBuffer** ppBuffer)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuDirectSoundCreateBuffer\n"
               "(\n"
               "   pdsbd                     : 0x%.08X\n"
               "   ppBuffer                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pdsbd, ppBuffer);
    }
#endif

    DSBUFFERDESC DSBufferDesc;
    WAVEFORMATEX hostFormat = {};

    if(ppBuffer == NULL || IsBadWritePtr(ppBuffer, sizeof(*ppBuffer)))
    {
        return DSERR_INVALIDPARAM;
    }
    *ppBuffer = NULL;
    if(pdsbd == NULL || IsBadReadPtr(pdsbd, sizeof(*pdsbd)))
    {
        return DSERR_INVALIDPARAM;
    }
    if(pdsbd->lpwfxFormat != NULL)
    {
        if(IsBadReadPtr(pdsbd->lpwfxFormat, sizeof(WAVEFORMATEX)))
        {
            return DSERR_BADFORMAT;
        }
        const DWORD formatBytes = sizeof(WAVEFORMATEX) + pdsbd->lpwfxFormat->cbSize;
        if(formatBytes > kStaticBufferWaveFormatCapacity ||
           IsBadReadPtr(pdsbd->lpwfxFormat, formatBytes))
        {
            return DSERR_BADFORMAT;
        }
    }

    // ******************************************************************
    // * Convert from Xbox to PC DSound
    // ******************************************************************
    {
        // Flags host DirectSound would not know what to do with. The control
        // flags are not among them by value: every Xbox voice takes volume,
        // pitch and mix bins, and the DSBCAPS_* constants do not line up
        // (Xbox CTRLVOLUME is host CTRLFREQUENCY).
        const DWORD dwAcceptableMask = kXbVoiceCtrl3D | 0x00000020 | 0x00000080 |
                                       0x00000100 | kXbBufferLocDefer |
                                       cxbx::audio::VoiceInternal3D | cxbx::audio::VoiceExternalData;
        const DWORD dwHostFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN |
                                  DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPOSITIONNOTIFY |
                                  DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS |
                                  (pdsbd->dwFlags & kXbBufferLocDefer);
        // The Xbox submix destinations: DSBCAPS_MIXIN, DSBCAPS_FXIN and
        // DSBCAPS_FXIN2 name buffers that only receive other voices' output
        // through SetOutputBuffer. Host DirectSound has no such flags: they
        // exist as ordinary host buffers that are never played, and the
        // voices routed into them play by their settings instead.
        const DWORD dwSubmixFlags = pdsbd->dwFlags & (kXbVoiceMixin | kXbBufferFxIn | kXbBufferFxIn2);

        if(pdsbd->dwFlags & (~(dwAcceptableMask | kXbVoiceMixin | kXbBufferFxIn | kXbBufferFxIn2)))
        {
            static int s_UnsupportedFlagWarnings = 0;
            if(s_UnsupportedFlagWarnings++ < 16)
            {
                printf("*Warning* use of unsupported pdsbd->dwFlags mask(s) (0x%.08X)\n",
                       pdsbd->dwFlags & (~(dwAcceptableMask | kXbVoiceMixin | kXbBufferFxIn | kXbBufferFxIn2)));
            }
        }

        DSBufferDesc.dwSize = sizeof(DSBufferDesc);
        DSBufferDesc.dwFlags = dwHostFlags;

        if(pdsbd->dwBufferBytes < DSBSIZE_MIN)
        {
            DSBufferDesc.dwBufferBytes = 16384; // NOTE: HACK: TEMPORARY FOR STELLA
        }
        else
        {
            DSBufferDesc.dwBufferBytes = pdsbd->dwBufferBytes;
        }

        DSBufferDesc.dwReserved = 0;
        DSBufferDesc.lpwfxFormat = pdsbd->lpwfxFormat;
        if(pdsbd->lpwfxFormat != NULL && pdsbd->lpwfxFormat->wFormatTag == kWaveFormatXboxAdpcm)
        {
            if(!ConfigureAdpcmHostFormat(pdsbd->lpwfxFormat, hostFormat))
            {
                return DSERR_BADFORMAT;
            }

            DSBufferDesc.lpwfxFormat = &hostFormat;
            const std::size_t decodedBytes = cxbx::audio::XboxAdpcmDecodedBytes(
                pdsbd->dwBufferBytes, pdsbd->lpwfxFormat->nChannels);
            if(decodedBytes >= DSBSIZE_MIN && decodedBytes <= MAXDWORD)
            {
                DSBufferDesc.dwBufferBytes = static_cast<DWORD>(decodedBytes);
            }
        }
        else if(pdsbd->lpwfxFormat == NULL && dwSubmixFlags != 0)
        {
            // A submix destination has no format on the Xbox (the XDK
            // requires NULL); host DirectSound demands one of every buffer.
            hostFormat.wFormatTag = WAVE_FORMAT_PCM;
            hostFormat.nChannels = 1;
            hostFormat.nSamplesPerSec = 22050;
            hostFormat.wBitsPerSample = 16;
            hostFormat.nBlockAlign = 2;
            hostFormat.nAvgBytesPerSec = 22050 * 2;
            DSBufferDesc.lpwfxFormat = &hostFormat;
        }
        DSBufferDesc.guid3DAlgorithm = DS3DALG_DEFAULT;
    }

    std::unique_ptr<X_CDirectSoundBuffer> buffer(new(std::nothrow) X_CDirectSoundBuffer());
    if(!buffer)
    {
        return E_OUTOFMEMORY;
    }
    buffer->EmuBufferFlags = DSBufferDesc.dwFlags;
    buffer->EmuBufferBytes = DSBufferDesc.dwBufferBytes;
    CacheStaticBufferFormat(buffer.get(), pdsbd->lpwfxFormat);
    const bool bSubmixDestination =
        (pdsbd->dwFlags & (kXbVoiceMixin | kXbBufferFxIn | kXbBufferFxIn2)) != 0;
    buffer->EmuMixBins.flags = pdsbd->dwFlags;
    // A submix destination has no format of its own on the Xbox: dsound.lib
    // gives it a mono 48 kHz one, so that its pitch is 0. Its input mixbin is
    // the descriptor's for DSBCAPS_FXIN, DSMIXBIN_SUBMIX for DSBCAPS_MIXIN.
    const bool bOwnFormat = pdsbd->lpwfxFormat != NULL && !bSubmixDestination;
    buffer->EmuMixBins.channels =
        bOwnFormat ? pdsbd->lpwfxFormat->nChannels : (bSubmixDestination ? 1 : 0);
    buffer->EmuMixBins.pitch = cxbx::audio::CalculatePitch(
        bOwnFormat ? pdsbd->lpwfxFormat->nSamplesPerSec : (bSubmixDestination ? 48000 : 0));
    buffer->EmuMixBins.headroom = cxbx::audio::DefaultHeadroom(pdsbd->dwFlags);
    buffer->EmuMixBins.inputMixBin =
        (pdsbd->dwFlags & (kXbBufferFxIn | kXbBufferFxIn2)) != 0 ? pdsbd->dwInputMixBin
        : bSubmixDestination                                     ? X_DSMIXBIN_SUBMIX
                                                                 : 0;
    AssignMixBins(&buffer->EmuMixBins,
                  (pdsbd->dwFlags & kXbBufferDefaultMixBins) != 0 ? NULL : pdsbd->lpMixBins);

    HRESULT hRet = EnsureDirectSoundDevice();
    if(FAILED(hRet))
    {
        return hRet;
    }
    hRet = CreateVoiceBuffer(DSBufferDesc, pdsbd->dwFlags, &buffer->EmuDirectSoundBuffer8);

    if(FAILED(hRet))
    {
        EmuWarning("CreateSoundBuffer FAILED");
    }
    else if(IsStaticXboxAdpcmBuffer(buffer.get()) &&
            pdsbd->dwBufferBytes != 0)
    {
        std::unique_ptr<std::uint8_t[]> encodedBuffer;
        std::unique_ptr<std::uint8_t[]> decodedBuffer;
        if(!AllocateStaticXboxAdpcmState(
               pdsbd->dwBufferBytes, pdsbd->lpwfxFormat->nChannels,
               encodedBuffer, decodedBuffer))
        {
            buffer->EmuDirectSoundBuffer8->Release();
            hRet = E_OUTOFMEMORY;
        }
        else
        {
            InstallStaticXboxAdpcmState(
                buffer.get(), pdsbd->dwBufferBytes, std::move(encodedBuffer),
                std::move(decodedBuffer), true);
        }
    }

    if(SUCCEEDED(hRet))
    {
        ApplyVoiceState(buffer->EmuDirectSoundBuffer8, buffer->EmuMixBins,
                        buffer->EmuMixBins.channels);
        RegisterBuffer(buffer.get());
        *ppBuffer = buffer.release();
    }

    return hRet;
}

// ******************************************************************
// * func: EmuDirectSoundCreateStream
// ******************************************************************
HRESULT WINAPI XTL::EmuDirectSoundCreateStream(
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuDirectSoundCreateStream\n"
               "(\n"
               "   pdssd                     : 0x%.08X\n"
               "   ppStream                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pdssd, ppStream);
    }
#endif

    HRESULT hRet = CreateHostStream(pdssd, ppStream);

#ifdef _DEBUG_TRACE
    if(pdssd != NULL && pdssd->lpwfxFormat != NULL)
    {
        printf("EmuDSound: stream format tag=0x%.04X channels=%u rate=%u bits=%u packet_cap=%u result=0x%.08X\n",
               pdssd->lpwfxFormat->wFormatTag,
               pdssd->lpwfxFormat->nChannels,
               pdssd->lpwfxFormat->nSamplesPerSec,
               pdssd->lpwfxFormat->wBitsPerSample,
               pdssd->dwMaxAttachedPackets,
               hRet);
    }
#endif

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSound8_CreateStream
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_CreateStream(
    LPDIRECTSOUND8 pThis,
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream,
    PVOID pUnknown)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_CreateStream\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pdssd                     : 0x%.08X\n"
               "   ppStream                  : 0x%.08X\n"
               "   pUnknown                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pdssd, ppStream, pUnknown);
    }
#endif

    HRESULT hRet = CreateHostStream(pdssd, ppStream);

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSound8_CreateBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_CreateBuffer(
    LPDIRECTSOUND8 pThis,
    X_DSBUFFERDESC* pdssd,
    X_CDirectSoundBuffer** ppBuffer,
    PVOID pUnknown)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_CreateBuffer\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pdssd                     : 0x%.08X\n"
               "   ppBuffer                  : 0x%.08X\n"
               "   pUnknown                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pdssd, ppBuffer, pUnknown);
        EmuSwapFS(); // XBox FS
    }
#endif

    return EmuDirectSoundCreateBuffer(pdssd, ppBuffer);
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetVolume
// ******************************************************************
ULONG WINAPI XTL::EmuCDirectSoundStream_SetVolume(X_CDirectSoundStream* pThis, LONG lVolume)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetVolume\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   lVolume                   : %d\n"
               ");\n",
               GetCurrentThreadId(), pThis, lVolume);
    }
#endif

    HRESULT hRet = E_INVALIDARG;
    {
        const RoutingLock lock;
        X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            X_DSoundStreamState* state = stream->EmuState;
            EnterCriticalSection(&state->Lock);
            // The voice volume attenuates every mixbin the voice is on.
            stream->EmuMixBins.volume = lVolume;
            ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
            hRet = DS_OK;
            LeaveCriticalSection(&state->Lock);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetRolloffFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetRolloffFactor(
    X_CDirectSoundStream* pThis,
    FLOAT fRolloffFactor,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetRolloffFactor\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fRolloffFactor            : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fRolloffFactor, dwApply);
    }
#endif

    // TODO: Actually SetRolloffFactor

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_AddRef
// ******************************************************************
ULONG WINAPI XTL::EmuCDirectSoundStream_AddRef(X_CDirectSoundStream* pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_AddRef\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    ULONG count = 0;
    if(stream != NULL)
    {
        count = static_cast<ULONG>(InterlockedIncrement(&stream->EmuRefCount));
    }

    EmuSwapFS(); // XBox FS

    return count;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_Release
// ******************************************************************
ULONG WINAPI XTL::EmuCDirectSoundStream_Release(X_CDirectSoundStream* pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_Release\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    ULONG count = 0;
    if(stream != NULL)
    {
        count = ReleaseStreamReference(stream);
    }

    EmuSwapFS(); // XBox FS

    return count;
}

// Host cursor positions are decoded bytes. Guest packet sizes and completion
// counts stay in the original encoding. The ring and each write start on a
// complete block, so even a wrapping write splits at a block boundary.
static HRESULT WriteStreamPacketLocked(XTL::X_DSoundStreamState* state,
                                       const XTL::X_XMEDIAPACKET& packet,
                                       DWORD& hostBytes)
{
    const auto& format = state->Format;
    const bool adpcm = format.wFormatTag == kWaveFormatXboxAdpcm;
    const DWORD guestBlock = format.nBlockAlign;
    const DWORD hostBlock = adpcm ? cxbx::audio::XboxAdpcmDecodedBlockBytes(format.nChannels)
                                  : state->HostFormat.nBlockAlign;
    if(guestBlock == 0 || hostBlock == 0 || packet.dwMaxSize == 0 ||
       packet.dwMaxSize % guestBlock != 0)
    {
        return E_INVALIDARG;
    }

    const uint64_t bytes = static_cast<uint64_t>(packet.dwMaxSize / guestBlock) * hostBlock;
    const uint64_t bufferedBytes = state->WrittenBytes - state->PlayedBytes;
    if(state->PacketCount >= state->PacketCapacity || bytes > state->BufferBytes ||
       bufferedBytes + bytes > state->BufferBytes)
    {
        return DSERR_OUTOFMEMORY;
    }

    hostBytes = static_cast<DWORD>(bytes);
    const DWORD offset = static_cast<DWORD>(state->WrittenBytes % state->BufferBytes);
    LPVOID first = nullptr;
    LPVOID second = nullptr;
    DWORD firstSize = 0;
    DWORD secondSize = 0;
    const HRESULT result = state->HostBuffer->Lock(
        offset, hostBytes, &first, &firstSize, &second, &secondSize, 0);
    if(FAILED(result))
    {
        return result;
    }

    const auto* source = static_cast<const BYTE*>(packet.pvBuffer);
    const auto writeRegion = [&](LPVOID region, DWORD size)
    {
        if(size == 0)
        {
            return true;
        }
        if(region == nullptr || size % hostBlock != 0)
        {
            return false;
        }
        auto* destination = static_cast<BYTE*>(region);
        const DWORD blocks = size / hostBlock;
        const DWORD sourceBytes = blocks * guestBlock;
        if(adpcm)
        {
            if(!cxbx::audio::DecodeXboxAdpcm(source, sourceBytes, format.nChannels,
                                             destination, size))
            {
                return false;
            }
        }
        else if(state->DownmixPcmToStereo)
        {
            cxbx::audio::DownmixPcm16ToStereo(source, blocks, format.nChannels, destination);
        }
        else
        {
            std::memcpy(destination, source, size);
        }
        source += sourceBytes;
        return true;
    };
    const bool written = firstSize <= hostBytes && secondSize == hostBytes - firstSize &&
                         writeRegion(first, firstSize) && writeRegion(second, secondSize);
    const HRESULT unlocked = state->HostBuffer->Unlock(first, firstSize, second, secondSize);
    return written ? unlocked : DSERR_BADFORMAT;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_Process
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_Process(
    X_CDirectSoundStream* pThis,
    const X_XMEDIAPACKET* pInputBuffer,
    const X_XMEDIAPACKET* pOutputBuffer)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_Process\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pInputBuffer              : 0x%.08X\n"
               "   pOutputBuffer             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pInputBuffer, pOutputBuffer);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL || pInputBuffer == NULL || pInputBuffer->pvBuffer == NULL || pOutputBuffer != NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    InterlockedIncrement(&stream->EmuRefCount);
    X_DSoundStreamState* state = stream->EmuState;
    PumpStream(state);

    EnterCriticalSection(&state->Lock);
    DWORD hostPacketBytes = 0;
    HRESULT hRet = WriteStreamPacketLocked(state, *pInputBuffer, hostPacketBytes);
    if(SUCCEEDED(hRet))
    {
        const DWORD packetIndex = (state->PacketHead + state->PacketCount) % state->PacketCapacity;
        StreamPacket& packet = state->Packets[packetIndex];
        packet.CompletedSize = pInputBuffer->pdwCompletedSize;
        packet.Status = pInputBuffer->pdwStatus;
        packet.CompletionEvent = state->Callback == NULL ? pInputBuffer->hCompletionEvent : NULL;
        packet.Context = state->Callback != NULL ? pInputBuffer->pContext : NULL;
        packet.TraceId = ++state->TraceSequence;
        packet.Size = pInputBuffer->dwMaxSize;
        state->WrittenBytes += hostPacketBytes;
        packet.EndPosition = state->WrittenBytes;
        state->PacketCount++;

        if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
        {
            cxbx::trace::RecordDetail(cxbx::trace::Event::AudioSubmit, state->TraceGeneration,
                                      packet.TraceId, packet.Size, state->PacketCount);
            cxbx::trace::RecordBinary(cxbx::trace::Event::AudioPacketQueued,
                                      pInputBuffer->dwMaxSize);
        }

        if(packet.CompletedSize != NULL)
        {
            *packet.CompletedSize = 0;
        }
        if(packet.Status != NULL)
        {
            *packet.Status = kXMediaPacketStatusPending;
        }

        if(!state->Playing && !state->Paused)
        {
            hRet = StartStreamPlaybackLocked(state);
        }

        if(FAILED(hRet))
        {
            state->PacketCount--;
            state->WrittenBytes -= hostPacketBytes;
            TraceStreamFinish(state, packet, kXMediaPacketStatusFailure);
            if(packet.Status != NULL)
            {
                *packet.Status = kXMediaPacketStatusFailure;
            }
        }
    }

    LeaveCriticalSection(&state->Lock);
    ReleaseStreamReference(stream);

    EmuSwapFS(); // XBox FS

    return hRet;
}

HRESULT WINAPI XTL::EmuCDirectSoundStream_GetInfo(
    X_CDirectSoundStream* pThis,
    X_XMEDIAINFO* pInfo)
{
    EmuSwapFS(); // Win2k/XP FS

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL || pInfo == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    X_DSoundStreamState* state = stream->EmuState;
    pInfo->dwFlags = 0x00000004;
    EnterCriticalSection(&state->Lock);
    pInfo->dwInputSize = state->Format.nBlockAlign;
    LeaveCriticalSection(&state->Lock);
    pInfo->dwOutputSize = 0;
    pInfo->dwMaxLookahead = 0;

    EmuSwapFS(); // XBox FS
    return DS_OK;
}

HRESULT WINAPI XTL::EmuCDirectSoundStream_GetStatus(
    X_CDirectSoundStream* pThis,
    LPDWORD pdwStatus)
{
    EmuSwapFS(); // Win2k/XP FS

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL || pdwStatus == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    InterlockedIncrement(&stream->EmuRefCount);
    X_DSoundStreamState* state = stream->EmuState;
    PumpStream(state);

    EnterCriticalSection(&state->Lock);
    DWORD status = 0;
    if(state->PacketCount < state->PacketCapacity)
    {
        status |= kXmoStatusAcceptInput;
    }
    if(state->Playing)
    {
        status |= kDsStreamStatusPlaying;
    }
    if(state->Paused)
    {
        status |= kDsStreamStatusPaused;
    }
    if(state->PacketCount == 0)
    {
        status |= kDsStreamStatusStarved;
    }
    *pdwStatus = status;
    LeaveCriticalSection(&state->Lock);

    ReleaseStreamReference(stream);
    EmuSwapFS(); // XBox FS
    return DS_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_Discontinuity
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_Discontinuity(X_CDirectSoundStream* pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_Discontinuity\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_Pause
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_Pause(
    PVOID pStream,
    DWORD dwPause)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_Pause\n"
               "(\n"
               "   pStream                   : 0x%.08X\n"
               "   dwPause                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pStream, dwPause);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pStream);
    if(stream == NULL || stream->EmuState == NULL || dwPause > kDsStreamPauseNoActivate)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    InterlockedIncrement(&stream->EmuRefCount);
    X_DSoundStreamState* state = stream->EmuState;
    PumpStream(state);

    EnterCriticalSection(&state->Lock);
    HRESULT hRet = DS_OK;
    switch(dwPause)
    {
        case kDsStreamPausePause:
        case kDsStreamPauseSynchPlayback:
        case kDsStreamPauseNoActivate:
            hRet = state->HostBuffer->Stop();
            if(SUCCEEDED(hRet))
            {
                if(state->CompletionTimer)
                {
                    SetThreadpoolTimer(state->CompletionTimer, nullptr, 0, 0);
                }
                state->Paused = true;
                state->Synchronized = dwPause == kDsStreamPauseSynchPlayback;
            }
            break;

        case kDsStreamPauseResume:
            state->Paused = false;
            state->Synchronized = false;
            hRet = StartStreamPlaybackLocked(state);
            break;
    }
    LeaveCriticalSection(&state->Lock);

    ReleaseStreamReference(stream);
    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSound8_AddRef
// ******************************************************************
ULONG WINAPI XTL::EmuIDirectSound8_AddRef(
    LPDIRECTSOUND8 pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_AddRef\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    ULONG uRet = pThis->AddRef();

    EmuSwapFS(); // XBox FS

    return uRet;
}

// ******************************************************************
// * func: EmuIDirectSound8_Release
// ******************************************************************
ULONG WINAPI XTL::EmuIDirectSound8_Release(
    LPDIRECTSOUND8 pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_Release\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    ULONG uRet = pThis->Release();

    // Drop the singleton cache once the host device is really gone, so a later
    // DirectSoundCreate re-creates it instead of handing back a freed pointer.
    if(uRet == 0 && pThis == g_pDSound8)
        g_pDSound8 = NULL;

    EmuSwapFS(); // XBox FS

    return uRet;
}

namespace
{
constexpr DWORD kXboxBufferPaused = 2;

HRESULT ResumeBuffer(XTL::X_CDirectSoundBuffer& buffer)
{
    if(buffer.EmuPausedStatus == 0 || !buffer.EmuDirectSoundBuffer8)
    {
        return DS_OK;
    }
    const HRESULT result = buffer.EmuDirectSoundBuffer8->Play(
        0, 0, buffer.EmuPausedStatus & DSBSTATUS_LOOPING ? DSBPLAY_LOOPING : 0);
    if(SUCCEEDED(result))
    {
        buffer.EmuPausedStatus = 0;
        buffer.EmuSynchPlayback = false;
    }
    return result;
}
} // namespace

// ******************************************************************
// * func: EmuIDirectSound8_SynchPlayback
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SynchPlayback(
    LPDIRECTSOUND8 pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SynchPlayback\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    HRESULT hRet = DS_OK;

    AcquireSRWLockShared(&g_DSoundStreamListLock);
    for(X_DSoundStreamState* state = g_DSoundStreams; state != NULL; state = state->Next)
    {
        EnterCriticalSection(&state->Lock);
        if(state->Synchronized)
        {
            state->Synchronized = false;
            state->Paused = false;

            const HRESULT streamResult = StartStreamPlaybackLocked(state);
            if(FAILED(streamResult) && SUCCEEDED(hRet))
            {
                hRet = streamResult;
            }
        }
        LeaveCriticalSection(&state->Lock);
    }
    ReleaseSRWLockShared(&g_DSoundStreamListLock);

    {
        const RoutingLock routingLock;
        AcquireSRWLockShared(&g_DSoundBufferListLock);
        for(auto* buffer = g_DSoundBuffers; buffer; buffer = buffer->EmuRegistryNext)
        {
            if(buffer->EmuSynchPlayback)
            {
                const HRESULT result = ResumeBuffer(*buffer);
                if(FAILED(result) && SUCCEEDED(hRet))
                {
                    hRet = result;
                }
            }
        }
        ReleaseSRWLockShared(&g_DSoundBufferListLock);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSound8_GetOutputLevels
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_GetOutputLevels(
    LPDIRECTSOUND8 pThis,
    PVOID pOutputLevels,
    BOOL fResetPeakValues)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_GetOutputLevels\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pOutputLevels             : 0x%.08X\n"
               "   fResetPeakValues          : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pOutputLevels, fResetPeakValues);
    }
#endif

    if(pOutputLevels != NULL)
    {
        ZeroMemory(pOutputLevels, 16 * sizeof(DWORD));
    }

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_DownloadEffectsImage
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_DownloadEffectsImage(
    LPDIRECTSOUND8 pThis,
    LPCVOID pvImageBuffer,
    DWORD dwImageSize,
    PVOID pImageLoc,   // TODO: Use this param
    PVOID* ppImageDesc // TODO: Use this param
)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_DownloadEffectsImage\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pvImageBuffer             : 0x%.08X\n"
               "   dwImageSize               : 0x%.08X\n"
               "   pImageLoc                 : 0x%.08X\n"
               "   ppImageDesc               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pvImageBuffer, dwImageSize, pImageLoc, ppImageDesc);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

HRESULT WINAPI XTL::EmuIDirectSound8_CommitEffectData(LPDIRECTSOUND8 device)
{
    // No deferred DSP writes until DownloadEffectsImage supports effects.
    return device != nullptr ? DS_OK : DSERR_INVALIDPARAM;
}

HRESULT WINAPI XTL::EmuIDirectSound8_SetEffectData(
    LPDIRECTSOUND8 device, DWORD, DWORD offset, LPCVOID data, DWORD size, DWORD apply)
{
    // DownloadEffectsImage does not instantiate a guest DSP. Accept parameter
    // writes without running native DSP code on the host DirectSound object.
    if(device == nullptr || (size != 0 && data == nullptr) || size > MAXDWORD - offset || apply > 1)
    {
        return DSERR_INVALIDPARAM;
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetHeadroom
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetHeadroom(
    PVOID pThis,
    DWORD dwHeadroom)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetHeadroom\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwHeadroom                : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwHeadroom);
    }
#endif

    // "The values for SetHeadroom and SetVolume are additive": a voice plays
    // at mixbin volume + volume - headroom.
    HRESULT hRet = DSERR_INVALIDPARAM;
    const RoutingLock lock;
    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream != NULL && stream->EmuState != NULL)
    {
        X_DSoundStreamState* state = stream->EmuState;
        EnterCriticalSection(&state->Lock);
        stream->EmuMixBins.headroom =
            dwHeadroom > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<LONG>(dwHeadroom);
        ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
        hRet = DS_OK;
        LeaveCriticalSection(&state->Lock);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeAngles
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetConeAngles(
    PVOID pThis,
    DWORD dwInsideConeAngle,
    DWORD dwOutsideConeAngle,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetConeAngles\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwInsideConeAngle         : 0x%.08X\n"
               "   dwOutsideConeAngle        : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwInsideConeAngle, dwOutsideConeAngle, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeOutsideVolume
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetConeOutsideVolume(
    PVOID pThis,
    LONG lConeOutsideVolume,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetConeOutsideVolume\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   lConeOutsideVolume        : %d\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, lConeOutsideVolume, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetAllParameters
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetAllParameters(
    PVOID pThis,
    PVOID pUnknown,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetAllParameters\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pUnknown                  : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pUnknown, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetMaxDistance
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetMaxDistance(
    PVOID pThis,
    D3DVALUE fMaxDistance,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetMaxDistance\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fMaxDistance              : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fMaxDistance, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetMinDistance
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetMinDistance(
    PVOID pThis,
    D3DVALUE fMinDistance,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetMinDistance\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fMinDistance              : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fMinDistance, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetVelocity
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetVelocity(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetVelocity\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeOrientation
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetConeOrientation(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetConeOrientation\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetPosition
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetPosition(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetPosition\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundStream_SetFrequency
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_SetFrequency(
    PVOID pThis,
    DWORD dwFrequency)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundStream_SetFrequency\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwFrequency               : %d\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwFrequency);
    }
#endif

    // "Internally, SetFrequency calls SetPitch": the pitch of the rate given,
    // or of the stream's format for 0.
    HRESULT hRet = DSERR_INVALIDPARAM;
    const RoutingLock lock;
    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream != NULL && stream->EmuState != NULL)
    {
        X_DSoundStreamState* state = stream->EmuState;
        EnterCriticalSection(&state->Lock);
        hRet = SetVoicePitch(
            &stream->EmuMixBins,
            cxbx::audio::CalculatePitch(dwFrequency != 0 ? dwFrequency
                                                         : state->Format.nSamplesPerSec));
        ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
        LeaveCriticalSection(&state->Lock);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetI3DL2Source
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetI3DL2Source(
    PVOID pThis,
    PVOID pds3db,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetI3DL2Source\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pds3db                    : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pds3db, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetOrientation
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetOrientation(
    LPDIRECTSOUND8 pThis,
    FLOAT xFront,
    FLOAT yFront,
    FLOAT zFront,
    FLOAT xTop,
    FLOAT yTop,
    FLOAT zTop,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetOrientation\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   xFront                    : %f\n"
               "   yFront                    : %f\n"
               "   zFront                    : %f\n"
               "   xTop                      : %f\n"
               "   yTop                      : %f\n"
               "   zTop                      : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, xFront, yFront, zFront, xTop, yTop, zTop, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetDistanceFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetDistanceFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDistanceFactor,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetDistanceFactor\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fDistanceFactor           : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fDistanceFactor, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetRolloffFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetRolloffFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fRolloffFactor,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetRolloffFactor\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fRolloffFactor            : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fRolloffFactor, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetDopplerFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetDopplerFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDopplerFactor,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetDopplerFactor\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   fDopplerFactor            : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, fDopplerFactor, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_CreateSoundBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_CreateSoundBuffer(
    LPDIRECTSOUND8 pThis,
    X_DSBUFFERDESC* pdsbd,
    X_CDirectSoundBuffer** ppBuffer,
    LPUNKNOWN pUnkOuter)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_CreateSoundBuffer\n"
               "(\n"
               "   pdsbd                     : 0x%.08X\n"
               "   ppBuffer                  : 0x%.08X\n"
               "   pUnkOuter                 : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pdsbd, ppBuffer, pUnkOuter);
        EmuSwapFS(); // XBox FS
    }
#endif

    return EmuDirectSoundCreateBuffer(pdsbd, ppBuffer);
}

// ******************************************************************
// * func: EmuIDirectSound8_CreateSoundStream
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_CreateSoundStream(
    LPDIRECTSOUND8 pThis,
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream,
    LPUNKNOWN pUnkOuter)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_CreateSoundStream\n"
               "(\n"
               "   pdssd                     : 0x%.08X\n"
               "   ppStream                  : 0x%.08X\n"
               "   pUnkOuter                 : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pdssd, ppStream, pUnkOuter);
        EmuSwapFS(); // XBox FS
    }
#endif

    return EmuDirectSoundCreateStream(pdssd, ppStream);
}

// ******************************************************************
// * func: EmuIDirectSound8_SetI3DL2Listener
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetI3DL2Listener(
    LPDIRECTSOUND8 pThis,
    PVOID pDummy, // TODO: fill this out
    DWORD dwApply)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetI3DL2Listener\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pDummy                    : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pDummy, dwApply);
        EmuSwapFS(); // XBox FS
    }
#endif

    // TODO: Actually do something

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetMixBinHeadroom
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetMixBinHeadroom(
    LPDIRECTSOUND8 pThis,
    DWORD dwMixBinMask,
    DWORD dwHeadroom)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetMixBinHeadroom\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwMixBinMask              : 0x%.08X\n"
               "   dwHeadroom                : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwMixBinMask, dwHeadroom);
        EmuSwapFS(); // XBox FS
    }
#endif

    // TODO: Actually do something

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetPosition
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetPosition(
    LPDIRECTSOUND8 pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetPosition\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
        EmuSwapFS(); // XBox FS
    }
#endif

    // TODO: Actually do something

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetPosition
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetVelocity(
    LPDIRECTSOUND8 pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetVelocity\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
        EmuSwapFS(); // XBox FS
    }
#endif

    // TODO: Actually do something

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetAllParameters
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetAllParameters(
    LPDIRECTSOUND8 pThis,
    LPVOID pTodo, // TODO: LPCDS3DLISTENER
    DWORD dwApply)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetAllParameters\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pTodo                     : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pTodo, dwApply);
        EmuSwapFS(); // XBox FS
    }
#endif

    // TODO: Actually do something

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetBufferData
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetBufferData(
    X_CDirectSoundBuffer* pThis,
    LPVOID pvBufferData,
    DWORD dwBufferBytes)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetBufferData\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pvBufferData              : 0x%.08X\n"
               "   dwBufferBytes             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pvBufferData, dwBufferBytes);
    }
#endif

    if(ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

    if(dwBufferBytes == 0)
    {
        pThis->EmuPcmBank = nullptr;
        pThis->EmuPcmBankBytes = 0;
        return DS_OK;
    }

    const HRESULT pendingResult = CommitStaticXboxAdpcmBuffer(pThis);
    if(FAILED(pendingResult) && pThis->EmuXboxAdpcmDirty)
    {
        return pendingResult;
    }

    const WAVEFORMATEX* guestFormat = GetStaticBufferFormat(pThis);
    WAVEFORMATEX hostFormat = {};
    const WAVEFORMATEX* replacementFormat = guestFormat;
    const void* hostData = pvBufferData;
    DWORD hostDataBytes = dwBufferBytes;
    std::unique_ptr<std::uint8_t[]> decodedData;
    std::unique_ptr<std::uint8_t[]> encodedData;

    if(guestFormat != NULL && guestFormat->wFormatTag == kWaveFormatXboxAdpcm)
    {
        const std::size_t decodedBytes = cxbx::audio::XboxAdpcmDecodedBytes(
            dwBufferBytes, guestFormat->nChannels);
        if(!ConfigureAdpcmHostFormat(guestFormat, hostFormat) || decodedBytes == 0 ||
           decodedBytes > MAXDWORD || pvBufferData == NULL ||
           IsBadReadPtr(pvBufferData, dwBufferBytes))
        {
            return DSERR_BADFORMAT;
        }

        if(!AllocateStaticXboxAdpcmState(
               dwBufferBytes, guestFormat->nChannels, encodedData,
               decodedData))
        {
            return E_OUTOFMEMORY;
        }

        std::memcpy(encodedData.get(), pvBufferData, dwBufferBytes);
        if(!cxbx::audio::DecodeXboxAdpcm(
               encodedData.get(), dwBufferBytes,
               guestFormat->nChannels, decodedData.get(), decodedBytes))
        {
            return DSERR_BADFORMAT;
        }

        replacementFormat = &hostFormat;
        hostData = decodedData.get();
        hostDataBytes = static_cast<DWORD>(decodedBytes);
    }

    if(!hostData || IsBadReadPtr(hostData, hostDataBytes))
    {
        return DSERR_INVALIDPARAM;
    }
    const auto upload = [&](IDirectSoundBuffer* host)
    {
        return UploadPcmRegion(host, static_cast<const BYTE*>(hostData), hostDataBytes);
    };
    HRESULT result = DS_OK;
    const DWORD hostBufferBytes = max(hostDataBytes, static_cast<DWORD>(DSBSIZE_MIN));
    if(hostBufferBytes != pThis->EmuBufferBytes || pThis->EmuDirectSoundBuffer8 == NULL)
    {
        DSBUFFERDESC descriptor = {};
        descriptor.dwSize = sizeof(descriptor);
        descriptor.dwFlags = pThis->EmuBufferFlags;
        descriptor.dwBufferBytes = hostBufferBytes;
        descriptor.lpwfxFormat = const_cast<WAVEFORMATEX*>(replacementFormat);
        descriptor.guid3DAlgorithm = DS3DALG_DEFAULT;

        if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
        {
            const WAVEFORMATEX* format = descriptor.lpwfxFormat;
            printf("AUDIO| static-buffer-resize this=0x%p old=0x%lX new=0x%lX flags=0x%lX format=%u/%u/%lu/%u\n",
                   pThis, pThis->EmuBufferBytes, hostBufferBytes, descriptor.dwFlags,
                   format != NULL ? format->wFormatTag : 0,
                   format != NULL ? format->nChannels : 0,
                   format != NULL ? format->nSamplesPerSec : 0,
                   format != NULL ? format->wBitsPerSample : 0);
        }

        result = ReplaceStaticVoice(*pThis, descriptor, pThis->EmuMixBins.channels, upload);
    }
    else
    {
        result = upload(pThis->EmuDirectSoundBuffer8);
        if(SUCCEEDED(result))
        {
            ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins, pThis->EmuMixBins.channels);
        }
    }
    if(FAILED(result))
    {
        return result;
    }

    if(guestFormat && guestFormat->wFormatTag == kWaveFormatXboxAdpcm)
    {
        InstallStaticXboxAdpcmState(pThis, dwBufferBytes, std::move(encodedData), std::move(decodedData), false);
    }
    else
    {
        ReleaseStaticXboxAdpcmState(pThis);
    }
    const bool pcm = guestFormat && guestFormat->wFormatTag == WAVE_FORMAT_PCM;
    pThis->EmuPcmBank = pcm ? static_cast<const BYTE*>(pvBufferData) : nullptr;
    pThis->EmuPcmBankBytes = pcm ? dwBufferBytes : 0;
    pThis->EmuPcmPlayStart = 0;
    pThis->EmuPcmRefreshOffset = MAXDWORD;
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetNotificationPositions
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetNotificationPositions(
    X_CDirectSoundBuffer* pThis,
    DWORD dwNotifyCount,
    const DSBPOSITIONNOTIFY* paNotifies)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

    if(ResolveBuffer(pThis) == NULL || pThis->EmuDirectSoundBuffer8 == NULL ||
       dwNotifyCount > kDsoundNotificationLimit ||
       (dwNotifyCount != 0 &&
        (paNotifies == NULL ||
         IsBadReadPtr(paNotifies, dwNotifyCount * sizeof(*paNotifies)))))
    {
        return DSERR_INVALIDPARAM;
    }

    std::unique_ptr<BufferNotifications> pending;
    if(dwNotifyCount != 0)
    {
        pending.reset(new(std::nothrow) BufferNotifications());
        if(!pending)
        {
            return E_OUTOFMEMORY;
        }
        pending->entries.reset(new(std::nothrow) DSBPOSITIONNOTIFY[dwNotifyCount]);
        if(!pending->entries)
        {
            return E_OUTOFMEMORY;
        }
        for(DWORD i = 0; i < dwNotifyCount; ++i)
        {
            auto& entry = pending->entries[i];
            entry.dwOffset = paNotifies[i].dwOffset;
            if(!DuplicateHandle(GetCurrentProcess(), paNotifies[i].hEventNotify, GetCurrentProcess(),
                                &entry.hEventNotify, 0, FALSE, DUPLICATE_SAME_ACCESS))
            {
                return DSERR_INVALIDPARAM;
            }
            ++pending->count;
        }
    }

    const HRESULT result = SetHostNotifications(pThis->EmuDirectSoundBuffer8, dwNotifyCount,
                                                pending ? pending->entries.get() : nullptr);
    if(SUCCEEDED(result))
    {
        pThis->EmuNotifications = std::move(pending);
    }
    return result;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetOutputBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetOutputBuffer(
    X_CDirectSoundBuffer* pThis,
    X_CDirectSoundBuffer* pOutputBuffer)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetOutputBuffer\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pOutputBuffer             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pOutputBuffer);
    }
#endif

    // The voice now plays into the mix-in buffer: through its mixbins, at
    // its volumes and at its pitch. A null destination has the voice play to
    // its own mixbins again, which keep what was set after it was routed.
    HRESULT hRet = DSERR_INVALIDPARAM;
    XTL::X_CDirectSoundBuffer* buffer = ResolveBuffer(pThis);
    if(buffer != NULL)
    {
        XTL::X_CDirectSoundBuffer* output =
            pOutputBuffer != NULL ? ResolveBuffer(pOutputBuffer) : NULL;
        if(pOutputBuffer == NULL || (output != NULL && output != buffer))
        {
            buffer->EmuRoute.Buffer = buffer;
            buffer->EmuRoute.Stream = NULL;
            SetVoiceOutputBuffer(&buffer->EmuRoute, &buffer->EmuMixBins, output);
            ApplyVoiceState(buffer->EmuDirectSoundBuffer8, buffer->EmuMixBins,
                            buffer->EmuMixBins.channels);
            hRet = DS_OK;
        }
    }

    return hRet;
}

static void ApplyBufferSettingsLocked(XTL::X_CDirectSoundBuffer* buffer);

// The calculator returns a complete frame. Keep it separate from SetVolume,
// SetPitch and SetMixBins so reapplying a frame cannot compound the effect.
static HRESULT UpdateBufferSpatial(XTL::X_CDirectSoundBuffer* object,
                                   const void* frame, bool enabled)
{
    const RoutingLock routingLock;
    auto* buffer = ResolveBuffer(object);
    if(buffer == nullptr)
    {
        return DSERR_INVALIDPARAM;
    }
    auto& voice = buffer->EmuMixBins;
    if(frame != nullptr)
    {
        if(IsBadReadPtr(frame, sizeof(voice.spatial)))
        {
            return DSERR_INVALIDPARAM;
        }
        std::memcpy(&voice.spatial, frame, sizeof(voice.spatial));
        voice.hasSpatialFrame = true;
    }
    else
    {
        voice.useSpatial = enabled;
    }
    ApplyBufferSettingsLocked(buffer);
    return DS_OK;
}

static HRESULT UpdateStreamSpatial(XTL::X_CDirectSoundStream* object,
                                   const void* frame, bool enabled)
{
    const RoutingLock routingLock;
    auto* stream = ResolveStream(object);
    if(stream == nullptr || stream->EmuState == nullptr ||
       (frame != nullptr && IsBadReadPtr(frame, sizeof(stream->EmuMixBins.spatial))))
    {
        return DSERR_INVALIDPARAM;
    }
    auto* state = stream->EmuState;
    EnterCriticalSection(&state->Lock);
    auto& voice = stream->EmuMixBins;
    if(frame != nullptr)
    {
        std::memcpy(&voice.spatial, frame, sizeof(voice.spatial));
        voice.hasSpatialFrame = true;
    }
    else
    {
        voice.useSpatial = enabled;
    }
    ApplyVoiceState(state->HostBuffer, voice, state->HostFormat.nChannels);
    LeaveCriticalSection(&state->Lock);
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Use3DVoiceData(
    X_CDirectSoundBuffer* pThis, BOOL bUse3DVoiceData)
{
    const HostAudioScope hostScope;
    return UpdateBufferSpatial(pThis, nullptr, bUse3DVoiceData != FALSE);
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_Use3DVoiceData(
    X_CDirectSoundStream* pThis, BOOL bUse3DVoiceData)
{
    const HostAudioScope hostScope;
    return UpdateStreamSpatial(pThis, nullptr, bUse3DVoiceData != FALSE);
}

// ******************************************************************
// * func: EmuCDirectSoundVoice_AcceptSetter
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundVoice_AcceptSetter(
    PVOID pThis,
    PVOID pArgument)
{
    EmuSwapFS(); // Win2k/XP FS

    // The sweep's members are Xbox-only voice parameters (envelopes,
    // filters, oscillators, 3D voice data, output-buffer routing...) with
    // no host DirectSound equivalent. Accept them and leave the argument
    // alone: it is whatever the swept member takes.
    (void)pThis;
    (void)pArgument;

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Set3DVoiceData(
    X_CDirectSoundBuffer* pThis, PVOID pVoiceData)
{
    const HostAudioScope hostScope;
    return pVoiceData != nullptr ? UpdateBufferSpatial(pThis, pVoiceData, true)
                                 : DSERR_INVALIDPARAM;
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_Set3DVoiceData(
    X_CDirectSoundStream* pThis, PVOID pVoiceData)
{
    const HostAudioScope hostScope;
    return pVoiceData != nullptr ? UpdateStreamSpatial(pThis, pVoiceData, true)
                                 : DSERR_INVALIDPARAM;
}

VOID WINAPI XTL::EmuIDirectSound3DCalculator_Calculate3D(
    PVOID pListener, PVOID pBuffer)
{
    const HostAudioScope hostScope;
    cxbx::audio::Listener3D listener;
    cxbx::audio::Source3D source;
    if(IsBadWritePtr(pListener, sizeof(listener)) ||
       (pBuffer != nullptr && IsBadWritePtr(pBuffer, sizeof(source))))
    {
        return;
    }
    std::memcpy(&listener, pListener, sizeof(listener));
    if(pBuffer != nullptr)
    {
        std::memcpy(&source, pBuffer, sizeof(source));
    }
    cxbx::audio::Calculate3D(listener, pBuffer != nullptr ? &source : nullptr);
    std::memcpy(pListener, &listener, sizeof(listener));
    if(pBuffer != nullptr)
    {
        std::memcpy(pBuffer, &source, sizeof(source));
    }
}

VOID WINAPI XTL::EmuIDirectSound3DCalculator_GetVoiceData(
    PVOID pListener, PVOID pBuffer, PVOID pI3DL2Listener,
    PVOID pI3DL2Buffer, PVOID pVoiceData)
{
    const HostAudioScope hostScope;
    cxbx::audio::Listener3D listener;
    cxbx::audio::Source3D source;
    cxbx::audio::VoiceData3D result;
    if(IsBadReadPtr(pListener, sizeof(listener)) || IsBadReadPtr(pBuffer, sizeof(source)) ||
       IsBadWritePtr(pVoiceData, sizeof(result)))
    {
        return;
    }
    std::memcpy(&listener, pListener, sizeof(listener));
    std::memcpy(&source, pBuffer, sizeof(source));
    std::memcpy(&result, pVoiceData, sizeof(result));

    // Arx uses a single zero endpoint for a linear fade. Reject oversized
    // and unreadable guest tables before any interpolation or pointer math.
    std::span<const float> curve;
    const auto* points = reinterpret_cast<const float*>(source.curveAddress);
    if(points != nullptr && source.curveCount != 0 && source.curveCount <= 65536 &&
       source.curveAddress % alignof(float) == 0 &&
       !IsBadReadPtr(points, source.curveCount * sizeof(float)))
    {
        curve = { points, source.curveCount };
    }
    cxbx::audio::CalculateVoiceData(listener, source, curve, result);

    // Direct and room levels precede the environmental filter parameters.
    // Preserve filter coefficients until the effects path consumes them.
    struct Levels
    {
        DWORD changes;
        LONG direct, directHF, room;
    };
    Levels levels;
    if(pI3DL2Listener != nullptr && pI3DL2Buffer != nullptr &&
       !IsBadReadPtr(pI3DL2Buffer, sizeof(levels)))
    {
        std::memcpy(&levels, pI3DL2Buffer, sizeof(levels));
        const LONG direct = source.mode == 2 ? 0 : levels.direct;
        const LONG room = source.mode == 2 ? 0 : levels.room;
        if(result.direct != direct || result.room != room)
        {
            result.direct = direct;
            result.room = room;
            result.changes |= 0x10;
        }
    }
    std::memcpy(pVoiceData, &result, sizeof(result));
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetPitch / EmuIDirectSoundStream_SetPitch
// ******************************************************************
// Pitch is absolute on Xbox: SetPitch(XAudioCalculatePitch(rate)) plays a
// voice at `rate` samples a second whatever its format says, so the host
// buffer plays at the pitch's rate.
static void ApplyBufferVoiceStateLocked(XTL::X_CDirectSoundBuffer* pThis)
{
    if(ResolveBuffer(pThis) != pThis)
    {
        return;
    }

    ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins,
                    pThis->EmuMixBins.channels);
}

static void ApplyStreamVoiceStateLocked(XTL::X_CDirectSoundStream* pThis)
{
    XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        return;
    }

    XTL::X_DSoundStreamState* state = stream->EmuState;
    EnterCriticalSection(&state->Lock);
    ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
    LeaveCriticalSection(&state->Lock);
}

// A mix-in buffer's settings are heard from the voices routed into it: they
// play by its mixbins, volumes and pitch. One level, the voice of a mix-in
// buffer is no mix-in buffer itself. Caller holds RoutingLock.
static void ApplyBufferSettingsLocked(XTL::X_CDirectSoundBuffer* pThis)
{
    if(ResolveBuffer(pThis) != pThis)
    {
        return;
    }

    ApplyBufferVoiceStateLocked(pThis);
    for(const XTL::X_DSRoutedVoice* pRoute = pThis->EmuSources; pRoute != NULL; pRoute = pRoute->Next)
    {
        if(pRoute->Buffer != NULL)
        {
            ApplyBufferVoiceStateLocked(pRoute->Buffer);
        }
        else if(pRoute->Stream != NULL)
        {
            ApplyStreamVoiceStateLocked(pRoute->Stream);
        }
    }
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetPitch(
    X_CDirectSoundBuffer* pThis,
    LONG lPitch)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = SetVoicePitch(&pThis->EmuMixBins, lPitch);
        ApplyBufferSettingsLocked(pThis);
    }

    return hRet;
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_SetPitch(
    X_CDirectSoundStream* pThis,
    LONG lPitch)
{
    EmuSwapFS(); // Win2k/XP FS

    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            X_DSoundStreamState* state = stream->EmuState;
            EnterCriticalSection(&state->Lock);
            hRet = SetVoicePitch(&stream->EmuMixBins, lPitch);
            ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
            LeaveCriticalSection(&state->Lock);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetVoiceProperties
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_GetVoiceProperties(
    X_CDirectSoundBuffer* pThis,
    X_DSVOICEPROPS* pVoiceProperties)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

    HRESULT hRet = DS_OK;
    if(ResolveBuffer(pThis) == NULL || IsBadWritePtr(pVoiceProperties, sizeof(*pVoiceProperties)))
    {
        hRet = DSERR_INVALIDPARAM;
    }
    else
    {
        ReadVoiceProperties(pThis->EmuMixBins, pVoiceProperties);
    }

    return hRet;
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_GetVoiceProperties(
    X_CDirectSoundStream* pThis,
    X_DSVOICEPROPS* pVoiceProperties)
{
    EmuSwapFS(); // Win2k/XP FS

    HRESULT hRet = DS_OK;
    if(pThis == NULL || IsBadWritePtr(pVoiceProperties, sizeof(*pVoiceProperties)))
    {
        hRet = DSERR_INVALIDPARAM;
    }
    else
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream == NULL || stream->EmuState == NULL)
        {
            hRet = DSERR_INVALIDPARAM;
        }
        else
        {
            ReadVoiceProperties(stream->EmuMixBins, pVoiceProperties);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetFormat
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetFormat(
    X_CDirectSoundBuffer* pThis,
    const WAVEFORMATEX* pWaveFormat)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetFormat\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pWaveFormat               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pWaveFormat);
    }
#endif

    if(ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }
    const WAVEFORMATEX* oldFormat = GetStaticBufferFormat(pThis);
    const WORD oldChannels = oldFormat != NULL ? oldFormat->nChannels : 0;
    const bool retainedXboxAdpcmState =
        pThis != NULL && pThis->EmuXboxAdpcmBuffer != NULL &&
        pWaveFormat != NULL &&
        pWaveFormat->wFormatTag == kWaveFormatXboxAdpcm &&
        pWaveFormat->nChannels == oldChannels;
    const HRESULT pendingResult = CommitStaticXboxAdpcmBuffer(pThis);
    if(FAILED(pendingResult) && pThis != NULL &&
       pThis->EmuXboxAdpcmDirty)
    {
        return pendingResult;
    }

    // Secondary host DirectSound buffers cannot change format in place. Cache
    // the requested format so a later SetBufferData resize can recreate the
    // buffer with the format selected by the title.
    if(!CacheStaticBufferFormat(pThis, pWaveFormat))
    {
        return DSERR_INVALIDPARAM;
    }
    if(!retainedXboxAdpcmState)
    {
        ReleaseStaticXboxAdpcmState(pThis);
    }

    // On Xbox the call also resets the mix-bin assignment and the pitch for
    // the new format.
    {
        ResetMixBinsForFormat(&pThis->EmuMixBins, pWaveFormat);
        pThis->EmuMixBins.pitch = cxbx::audio::CalculatePitch(pWaveFormat->nSamplesPerSec);
        ApplyBufferSettingsLocked(pThis);
    }

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetPlayRegion
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetPlayRegion(
    X_CDirectSoundBuffer* pThis,
    DWORD dwPlayStart,
    DWORD dwPlayLength)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetPlayRegion\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwPlayStart               : 0x%.08X\n"
               "   dwPlayLength              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwPlayStart, dwPlayLength);
    }
#endif

    if(ResolveBuffer(pThis) == nullptr || pThis->EmuDirectSoundBuffer8 == nullptr)
    {
        return DSERR_INVALIDPARAM;
    }
    const bool adpcm = IsStaticXboxAdpcmBuffer(pThis);
    if(!adpcm && pThis->EmuPcmBank == nullptr)
    {
        // A voice created without external storage has no bound bank.
        return DS_OK;
    }

    const WAVEFORMATEX* format = GetStaticBufferFormat(pThis);
    WAVEFORMATEX hostFormat = {};
    const DWORD bankBytes = adpcm ? pThis->EmuGuestBufferBytes : pThis->EmuPcmBankBytes;
    if(format == nullptr || format->nBlockAlign == 0 || dwPlayStart >= bankBytes ||
       dwPlayStart % format->nBlockAlign != 0)
    {
        return DSERR_INVALIDPARAM;
    }
    const DWORD remaining = bankBytes - dwPlayStart;
    const DWORD length = dwPlayLength == 0 ? remaining : dwPlayLength;
    if(length > remaining || length % format->nBlockAlign != 0)
    {
        return DSERR_INVALIDPARAM;
    }
    DWORD hostBytes = length;
    if(adpcm)
    {
        const auto decodedBytes = cxbx::audio::XboxAdpcmDecodedBytes(length, format->nChannels);
        if(!ConfigureAdpcmHostFormat(format, hostFormat) || decodedBytes == 0 || decodedBytes > MAXDWORD)
        {
            return DSERR_INVALIDPARAM;
        }
        if(dwPlayStart == pThis->EmuXboxAdpcmPlayStart && length == pThis->EmuXboxAdpcmPlayBytes)
        {
            return CommitStaticXboxAdpcmBuffer(pThis);
        }
        hostBytes = static_cast<DWORD>(decodedBytes);
    }
    else
    {
        if(format->wFormatTag != WAVE_FORMAT_PCM || IsBadReadPtr(pThis->EmuPcmBank + dwPlayStart, length))
        {
            return DSERR_INVALIDPARAM;
        }
        hostFormat = *format;
        hostFormat.cbSize = 0;
    }

    // XACT binds a whole wave bank, selects a cue and seeks to zero.
    // Give DirectSound exactly that cue so cursor zero, natural completion
    // and looping all refer to the selected samples.
    DSBUFFERDESC descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    descriptor.dwFlags = pThis->EmuBufferFlags;
    descriptor.dwBufferBytes = hostBytes;
    descriptor.lpwfxFormat = &hostFormat;
    descriptor.guid3DAlgorithm = DS3DALG_DEFAULT;
    const HRESULT result = ReplaceStaticVoice(*pThis, descriptor, hostFormat.nChannels,
                                              [&](IDirectSoundBuffer* host)
                                              {
                                                  return adpcm ? UploadStaticXboxAdpcmRegion(pThis, host, dwPlayStart, length, hostBytes)
                                                               : UploadPcmRegion(host, pThis->EmuPcmBank + dwPlayStart, length);
                                              });
    if(FAILED(result))
    {
        return result;
    }
    if(adpcm)
    {
        pThis->EmuXboxAdpcmPlayStart = dwPlayStart;
        pThis->EmuXboxAdpcmPlayBytes = length;
        pThis->EmuXboxAdpcmDirty = FALSE;
    }
    else
    {
        pThis->EmuPcmPlayStart = dwPlayStart;
        pThis->EmuPcmRefreshOffset = MAXDWORD;
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetLoopRegion
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetLoopRegion(
    X_CDirectSoundBuffer* pThis,
    DWORD dwLoopStart,
    DWORD dwLoopLength)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetLoopRegion\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwLoopStart               : 0x%.08X\n"
               "   dwLoopLength              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwLoopStart, dwLoopLength);
    }
#endif

    // Todo: Translate params, then make the PC DirectSound call

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetVolume
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetVolume(
    X_CDirectSoundBuffer* pThis,
    LONG lVolume)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetVolume\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   lVolume                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, lVolume);
    }
#endif

    // The voice volume attenuates every mixbin the voice is on.
    if(ResolveBuffer(pThis) != NULL)
    {
        pThis->EmuMixBins.volume = lVolume;
        ApplyBufferSettingsLocked(pThis);
    }

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetHeadroom
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetHeadroom(
    X_CDirectSoundBuffer* pThis,
    DWORD dwHeadroom)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetHeadroom\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwHeadroom                : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwHeadroom);
    }
#endif

    // "The values for SetHeadroom and SetVolume are additive": a voice plays
    // at mixbin volume + volume - headroom.
    if(ResolveBuffer(pThis) != NULL)
    {
        pThis->EmuMixBins.headroom =
            dwHeadroom > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<LONG>(dwHeadroom);
        ApplyBufferSettingsLocked(pThis);
    }

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetCurrentPosition
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetCurrentPosition(
    X_CDirectSoundBuffer* pThis,
    DWORD dwNewPosition)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetCurrentPosition\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwNewPosition             : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwNewPosition);
    }
#endif

    if(pThis == NULL || pThis->EmuDirectSoundBuffer8 == NULL)
    {
        return DS_OK;
    }

    HRESULT hRet = CommitStaticXboxAdpcmBuffer(pThis);
    if(SUCCEEDED(hRet) && IsStaticXboxAdpcmBuffer(pThis))
    {
        dwNewPosition =
            StaticXboxAdpcmGuestToHostPosition(pThis, dwNewPosition);
    }

    // NOTE: TODO: This call *will* (by MSDN) fail on primary buffers!
    if(SUCCEEDED(hRet))
    {
        hRet =
            pThis->EmuDirectSoundBuffer8->SetCurrentPosition(dwNewPosition);
    }

    if(FAILED(hRet))
    {
        EmuWarning("SetCurrentPosition FAILED");
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetCurrentPosition
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_GetCurrentPosition(
    X_CDirectSoundBuffer* pThis,
    PDWORD pdwCurrentPlayCursor,
    PDWORD pdwCurrentWriteCursor)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_GetCurrentPosition\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pdwCurrentPlayCursor      : 0x%.08X\n"
               "   pdwCurrentWriteCursor     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pdwCurrentPlayCursor, pdwCurrentWriteCursor);
    }
#endif

    if(pThis == NULL || pThis->EmuDirectSoundBuffer8 == NULL)
    {
        if(pdwCurrentPlayCursor != NULL)
        {
            *pdwCurrentPlayCursor = 0;
        }
        if(pdwCurrentWriteCursor != NULL)
        {
            *pdwCurrentWriteCursor = 0;
        }

        return DS_OK;
    }

    HRESULT hRet = CommitStaticXboxAdpcmBuffer(pThis);
    DWORD hostPlayCursor = 0;
    DWORD hostWriteCursor = 0;
    if(SUCCEEDED(hRet))
    {
        // NOTE: TODO: This call always seems to fail on primary buffers!
        const bool ring = pThis->EmuPcmBank && pThis->EmuBufferBytes < pThis->EmuPcmBankBytes;
        hRet = pThis->EmuDirectSoundBuffer8->GetCurrentPosition(
            ring || pdwCurrentPlayCursor != NULL ? &hostPlayCursor : NULL,
            ring || pdwCurrentWriteCursor != NULL ? &hostWriteCursor : NULL);
        if(ring && SUCCEEDED(hRet))
        {
            RefreshPcmRing(pThis, hostPlayCursor, hostWriteCursor);
        }
    }

    if(SUCCEEDED(hRet))
    {
        if(pdwCurrentPlayCursor != NULL)
        {
            *pdwCurrentPlayCursor = IsStaticXboxAdpcmBuffer(pThis)
                                        ? StaticXboxAdpcmHostToGuestPosition(
                                              pThis, hostPlayCursor)
                                        : hostPlayCursor;
        }
        if(pdwCurrentWriteCursor != NULL)
        {
            *pdwCurrentWriteCursor = IsStaticXboxAdpcmBuffer(pThis)
                                         ? StaticXboxAdpcmHostToGuestPosition(
                                               pThis, hostWriteCursor)
                                         : hostWriteCursor;
        }
    }

    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
    {
        static thread_local X_CDirectSoundBuffer* s_LastBuffer = NULL;
        static thread_local DWORD s_LastPlayCursor = MAXDWORD;
        static thread_local DWORD s_LastWriteCursor = MAXDWORD;
        const DWORD playCursor = pdwCurrentPlayCursor != NULL ? *pdwCurrentPlayCursor : 0;
        const DWORD writeCursor = pdwCurrentWriteCursor != NULL ? *pdwCurrentWriteCursor : 0;

        if(FAILED(hRet) || pThis != s_LastBuffer || playCursor != s_LastPlayCursor ||
           writeCursor != s_LastWriteCursor)
        {
            printf("AUDIO| static-buffer-position this=0x%p result=0x%lX play=0x%lX write=0x%lX\n",
                   pThis, hRet, playCursor, writeCursor);
            s_LastBuffer = pThis;
            s_LastPlayCursor = playCursor;
            s_LastWriteCursor = writeCursor;
        }
    }

    if(FAILED(hRet))
    {
        EmuWarning("GetCurrentPosition FAILED");
    }

    return hRet;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetEG(X_CDirectSoundBuffer* buffer, const void* descriptor)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    DWORD envelope[10]{};
    if(!ResolveBuffer(buffer) ||
       !ReadProcessMemory(GetCurrentProcess(), descriptor, envelope, sizeof(envelope), nullptr) ||
       envelope[0] > 1 || envelope[1] > 3)
    {
        return DSERR_INVALIDPARAM;
    }
    memcpy(buffer->EmuEnvelope[envelope[0]], envelope, sizeof(envelope));
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetFilter(X_CDirectSoundBuffer* buffer, const void* descriptor)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    DWORD filter[6]{};
    if(!ResolveBuffer(buffer) ||
       !ReadProcessMemory(GetCurrentProcess(), descriptor, filter, sizeof(filter), nullptr) ||
       filter[0] > 3)
    {
        return DSERR_INVALIDPARAM;
    }
    memcpy(buffer->EmuFilter, filter, sizeof(filter));
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Pause(X_CDirectSoundBuffer* buffer, DWORD mode)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(!ResolveBuffer(buffer) || mode > 2)
    {
        return DSERR_INVALIDPARAM;
    }
    if(mode == 0)
    {
        return ResumeBuffer(*buffer);
    }
    auto* host = buffer->EmuDirectSoundBuffer8;
    if(!host)
    {
        return DS_OK;
    }
    if(!buffer->EmuPausedStatus)
    {
        DWORD status = 0;
        const HRESULT result = host->GetStatus(&status);
        if(FAILED(result) || !(status & DSBSTATUS_PLAYING))
        {
            return result;
        }
        // DirectSound Stop preserves the cursor. Save the loop bit for resume.
        const HRESULT stopped = host->Stop();
        if(FAILED(stopped))
        {
            return stopped;
        }
        buffer->EmuPausedStatus = kXboxBufferPaused | (status & DSBSTATUS_LOOPING);
    }
    buffer->EmuSynchPlayback = mode == 2;
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Play
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Play(
    X_CDirectSoundBuffer* pThis,
    DWORD dwReserved1,
    DWORD dwReserved2,
    DWORD dwFlags)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Play\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwReserved1               : 0x%.08X\n"
               "   dwReserved2               : 0x%.08X\n"
               "   dwFlags                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwReserved1, dwReserved2, dwFlags);
    }
#endif

    // The Xbox has two flags more than the host. FROMSTART plays from the
    // beginning whatever the position; SYNCHPLAYBACK resets it the same way,
    // and a buffer waiting for SynchPlayback is not modelled: it starts at
    // once. Both are a SetCurrentPosition(0) to the host. What else comes
    // is unknown: keep LOOPING and play anyway rather than failing over it.
    const DWORD dwXboxFlags = DSBPLAY_LOOPING | kXbPlayFromStart | kXbPlaySynchPlayback;
    if(dwFlags & (~dwXboxFlags))
    {
        EmuWarning("Unsupported Playing Flags (0x%.08X)", dwFlags);
    }

    if(pThis == NULL)
    {
        return DS_OK;
    }
    if(ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }
    if(pThis->EmuDirectSoundBuffer8 == NULL)
    {
        return DS_OK;
    }

    HRESULT hRet = CommitStaticXboxAdpcmBuffer(pThis);
    if(SUCCEEDED(hRet) && (dwFlags & (kXbPlayFromStart | kXbPlaySynchPlayback)) != 0)
    {
        hRet = pThis->EmuDirectSoundBuffer8->SetCurrentPosition(0);
    }

    if(SUCCEEDED(hRet))
    {
        // The volume, pan and frequency of the voice as it stands now: the
        // host buffer may be a replacement created since they were set.
        ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins,
                        pThis->EmuMixBins.channels);
        hRet = pThis->EmuDirectSoundBuffer8->Play(0, 0, dwFlags & DSBPLAY_LOOPING);
        if(SUCCEEDED(hRet))
        {
            pThis->EmuPausedStatus = 0;
            pThis->EmuSynchPlayback = false;
        }
    }

    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
    {
        printf("AUDIO| static-buffer-play this=0x%p flags=0x%lX result=0x%lX\n",
               pThis, dwFlags, hRet);
    }

    return hRet;
}

// ******************************************************************
// * CMcpxBuffer thiscall shims (the 5849 LTCG Play/Stop chain)
// ******************************************************************
// The LTCG build flattened the public IDirectSoundBuffer Play/Stop chain:
// XACT and the title reach the low-level CMcpxBuffer methods directly
// through vtables, and the XRef-consuming signatures for the public
// entries do not match the LTCG bodies (cxbxdbg xrefgaps flags both Play
// bodies unhooked). The CMcpxBuffer object overlays X_CDirectSoundBuffer --
// the same pointer identity the HLE SetBufferData path already sees -- so
// these shims only translate thiscall to the stdcall Emu wrappers; without
// them a working pump walks the raw chain into the XRef-failure stub.
// clang-format off
extern "C" HRESULT WINAPI EmuMcpxBuffer_PlayTarget(XTL::X_CDirectSoundBuffer* pThis,
                                                   DWORD dwReserved1, DWORD dwReserved2,
                                                   DWORD dwFlags)
{
    return XTL::EmuIDirectSoundBuffer8_Play(pThis, dwReserved1, dwReserved2, dwFlags);
}

// ?Play@CMcpxBuffer@@QAEJK@Z -- thiscall, one stack argument (flags).
extern "C" __declspec(naked) VOID WINAPI EmuMcpxBuffer_Play()
{
    __asm
    {
        push dword ptr [esp + 4]  // guest flags argument
        push 0                    // dwReserved2
        push 0                    // dwReserved1
        push ecx                  // pThis
        call EmuMcpxBuffer_PlayTarget
        ret 4                     // thiscall: callee cleans the one guest argument
    }
}

// The state-gated variant: plays only when the buffer state byte (offset
// 0x12) reads 3, with the looping flag taken from bit 9 of the state word,
// replicating the computation the raw body performed before its leaf call.
extern "C" __declspec(naked) VOID WINAPI EmuMcpxBuffer_PlayStateGated()
{
    __asm
    {
        mov dl, byte ptr [ecx + 0x12]
        and dl, 3
        cmp dl, 3
        jne play_done
        movzx eax, word ptr [ecx + 0x12]
        shr eax, 9
        and eax, 1
        push eax                  // computed looping flag
        push 0
        push 0
        push ecx
        call EmuMcpxBuffer_PlayTarget
    play_done:
        xor eax, eax
        ret
    }
}

extern "C" HRESULT WINAPI EmuMcpxBuffer_StopTarget(XTL::X_CDirectSoundBuffer* pThis)
{
    return XTL::EmuIDirectSoundBuffer8_Stop(pThis);
}

// ?Stop@CMcpxBuffer@@QAEJK@Z -- thiscall, one stack argument (flags,
// ignored by the HLE Stop).
extern "C" __declspec(naked) VOID WINAPI EmuMcpxBuffer_Stop()
{
    __asm
    {
        push ecx
        call EmuMcpxBuffer_StopTarget
        ret 4
    }
}
// clang-format on

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_PlayEx
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_PlayEx(
    X_CDirectSoundBuffer* pThis,
    LONGLONG rtTimeStamp,
    DWORD dwFlags)
{
    // Host DirectSound has no timestamped static-buffer start. NestopiaX
    // passes zero and only needs the Xbox flags translated by Play.
    (void)rtTimeStamp;
    return EmuIDirectSoundBuffer8_Play(pThis, 0, 0, dwFlags);
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Stop
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Stop(
    X_CDirectSoundBuffer* pThis)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Stop\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    HRESULT hRet = DS_OK;

    if(pThis != NULL && pThis->EmuDirectSoundBuffer8 != NULL)
    {
        hRet = CommitStaticXboxAdpcmBuffer(pThis);
        const HRESULT stopResult = pThis->EmuDirectSoundBuffer8->Stop();
        if(SUCCEEDED(stopResult))
        {
            pThis->EmuPausedStatus = 0;
            pThis->EmuSynchPlayback = false;
        }
        if(SUCCEEDED(hRet))
        {
            hRet = stopResult;
        }
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_StopEx
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_StopEx(
    X_CDirectSoundBuffer* pThis,
    LONGLONG rtTimeStamp,
    DWORD dwFlags)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_StopEx\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   rtTimeStamp               : 0x%.016I64X\n"
               "   dwFlags                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, rtTimeStamp, dwFlags);
    }
#endif

    HRESULT hRet = DS_OK;
    if(pThis != NULL && pThis->EmuDirectSoundBuffer8 != NULL)
    {
        hRet = CommitStaticXboxAdpcmBuffer(pThis);
        const HRESULT stopResult = pThis->EmuDirectSoundBuffer8->Stop();
        if(SUCCEEDED(stopResult))
        {
            pThis->EmuPausedStatus = 0;
            pThis->EmuSynchPlayback = false;
        }
        if(SUCCEEDED(hRet))
        {
            hRet = stopResult;
        }
    }

    return hRet;
}

// ******************************************************************
// * func: EmuDirectSoundUseFullHRTF
// ******************************************************************
VOID WINAPI XTL::EmuDirectSoundUseFullHRTF()
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuDirectSoundUseFullHRTF();\n", GetCurrentThreadId());
#endif

    // Selects the full HRTF 3D-audio filter set on the Xbox DSP. The host
    // has no DSP; the guest implementation initializes MCPX state that
    // NULL-derefs against the register-level APU model, so accept and ignore.

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuXAudioDownloadEffectsImage
// ******************************************************************
HRESULT WINAPI XTL::EmuXAudioDownloadEffectsImage(
    LPCSTR pszImageName,
    LPVOID pImageLoc,
    DWORD dwFlags,
    LPVOID* ppImageDesc)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuXAudioDownloadEffectsImage\n"
               "(\n"
               "   pszImageName              : 0x%.08X\n"
               "   pImageLoc                 : 0x%.08X\n"
               "   dwFlags                   : 0x%.08X\n"
               "   ppImageDesc               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pszImageName, pImageLoc, dwFlags, ppImageDesc);
    }
#endif

    // Loads a DSP effects image (dsstdfx.bin) into the Xbox GP DSP. The host
    // has no DSP; MUST be hooked -- the guest implementation cold-boots the
    // whole MCPX core (CMcpxCore::SetupEncodeProcessor NULL-derefs against
    // the register-level APU model). Hand back a zeroed image description so
    // callers that read effect indices get benign state.
    static DWORD s_ZeroImageDesc[64] = { 0 };

    if(ppImageDesc != 0)
        *ppImageDesc = s_ZeroImageDesc;

    EmuSwapFS(); // XBox FS

    return S_OK;
}

// ******************************************************************
// * func: EmuDirectSoundDoWork
// ******************************************************************
VOID WINAPI XTL::EmuDirectSoundDoWork()
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuDirectSoundDoWork();\n", GetCurrentThreadId());
#endif

    {
        const RoutingLock lock;
        AcquireSRWLockShared(&g_StaticXboxAdpcmBufferListLock);
        X_CDirectSoundBuffer* staticBuffer = g_StaticXboxAdpcmBuffers;
        while(staticBuffer != NULL)
        {
            CommitStaticXboxAdpcmBuffer(staticBuffer);
            staticBuffer = staticBuffer->EmuXboxAdpcmNext;
        }
        ReleaseSRWLockShared(&g_StaticXboxAdpcmBufferListLock);
    }

    X_DSoundStreamState* state = NULL;
    AcquireSRWLockShared(&g_DSoundStreamListLock);
    state = g_DSoundStreams;
    if(state != NULL)
    {
        InterlockedIncrement(&state->Owner->EmuRefCount);
    }
    ReleaseSRWLockShared(&g_DSoundStreamListLock);

    while(state != NULL)
    {
        X_DSoundStreamState* next = NULL;
        AcquireSRWLockShared(&g_DSoundStreamListLock);
        next = state->Next;
        if(next != NULL)
        {
            InterlockedIncrement(&next->Owner->EmuRefCount);
        }
        ReleaseSRWLockShared(&g_DSoundStreamListLock);

        X_CDirectSoundStream* owner = state->Owner;
        PumpStream(state);
        ReleaseStreamReference(owner);
        state = next;
    }

    EmuSwapFS(); // XBox FS
}

// ******************************************************************
// * func: EmuCDirectSoundStream_Flush
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSoundStream_Flush(X_CDirectSoundStream* pThis)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuCDirectSoundStream_Flush(0x%.08X);\n", GetCurrentThreadId(), pThis);
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    InterlockedIncrement(&stream->EmuRefCount);
    FlushStream(stream->EmuState, true);
    ReleaseStreamReference(stream);

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_FlushEx
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_FlushEx(
    X_CDirectSoundStream* pThis,
    DWORD dwFlags,
    LONGLONG rtTimeStamp)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_FlushEx(0x%.08X, 0x%.08X);\n", GetCurrentThreadId(), pThis, dwFlags);
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    InterlockedIncrement(&stream->EmuRefCount);
    FlushStream(stream->EmuState, true);
    ReleaseStreamReference(stream);

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetEG
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetEG(
    X_CDirectSoundStream* pThis,
    LPVOID pEnvelopeDesc)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetEG(0x%.08X, 0x%.08X);\n", GetCurrentThreadId(), pThis, pEnvelopeDesc);
#endif

    // Xbox-only DSP envelope generator; accept and ignore.

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetMixBins
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetMixBins(
    X_CDirectSoundStream* pThis,
    const X_DSMIXBINS* pMixBins)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetMixBins(0x%.08X, 0x%.08X);\n", GetCurrentThreadId(), pThis, pMixBins);
#endif

    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            EnterCriticalSection(&state->Lock);
            hRet = AssignMixBins(&stream->EmuMixBins, pMixBins);
            if(SUCCEEDED(hRet))
            {
                ApplyVoiceState(state->HostBuffer, stream->EmuMixBins,
                                state->HostFormat.nChannels);
            }
            LeaveCriticalSection(&state->Lock);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetMixBinVolumes
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetMixBinVolumes(
    X_CDirectSoundStream* pThis,
    const X_DSMIXBINS* pMixBins)
{
    EmuSwapFS(); // Win2k/XP FS

    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            EnterCriticalSection(&state->Lock);
            hRet = SetMixBinVolumes(&stream->EmuMixBins, pMixBins);
            if(SUCCEEDED(hRet))
            {
                ApplyVoiceState(state->HostBuffer, stream->EmuMixBins,
                                state->HostFormat.nChannels);
            }
            LeaveCriticalSection(&state->Lock);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetOutputBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetOutputBuffer(
    X_CDirectSoundStream* pThis,
    X_CDirectSoundBuffer* pOutputBuffer)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetOutputBuffer(0x%.08X, 0x%.08X);\n", GetCurrentThreadId(), pThis, pOutputBuffer);
#endif

    // The stream now plays into the mix-in buffer: through its mixbins, at
    // its volumes and at its pitch. A null destination has it play to its
    // own mixbins again, which keep what was set after it was routed.
    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        XTL::X_CDirectSoundBuffer* output =
            pOutputBuffer != NULL ? ResolveBuffer(pOutputBuffer) : NULL;
        if(stream != NULL && stream->EmuState != NULL &&
           (pOutputBuffer == NULL || output != NULL))
        {
            stream->EmuRoute.Buffer = NULL;
            stream->EmuRoute.Stream = stream;
            SetVoiceOutputBuffer(&stream->EmuRoute, &stream->EmuMixBins, output);
            ApplyStreamVoiceStateLocked(stream);
            hRet = DS_OK;
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundStream_SetFormat
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundStream_SetFormat(
    X_CDirectSoundStream* pThis,
    const WAVEFORMATEX* pWaveFormat)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetFormat(0x%.08X, 0x%.08X);\n", GetCurrentThreadId(), pThis, pWaveFormat);
#endif

    HRESULT hRet = DSERR_INVALIDPARAM;
    if(pWaveFormat != NULL && !IsBadReadPtr(pWaveFormat, sizeof(WAVEFORMATEX)))
    {
        const RoutingLock lock;
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            EnterCriticalSection(&state->Lock);
            hRet = ConfigureStreamBuffer(state, stream->EmuMixBins.flags, pWaveFormat);
            if(SUCCEEDED(hRet))
            {
                hRet = ResetMixBinsForFormat(&stream->EmuMixBins, pWaveFormat);
                stream->EmuMixBins.pitch =
                    cxbx::audio::CalculatePitch(state->Format.nSamplesPerSec);
                ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
            }
            LeaveCriticalSection(&state->Lock);
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * EmuBufferLockRecord
// ******************************************************************
// Xbox buffer memory is CPU-visible, so the guest-side IDirectSoundBuffer::
// Unlock is a call-free no-op we cannot signature (see DSound.1.0.5849.inl)
// -- the host lock from a previous EmuIDirectSoundBuffer8_Lock is therefore
// never released by the title. Mirror the surface/texture LockRect pattern:
// remember each buffer's outstanding host lock and release it on the NEXT
// Lock of that buffer (the data commits one cycle late, which host DSound
// tolerates for the ring-update pattern titles use).
struct EmuBufferLockRecord
{
    XTL::IDirectSoundBuffer* pBuffer;
    PVOID pv1;
    DWORD cb1;
    PVOID pv2;
    DWORD cb2;
};
static EmuBufferLockRecord g_EmuBufferLocks[16] = { 0 };

static void EmuBufferUnlockPrevious(XTL::IDirectSoundBuffer* pBuffer)
{
    // A NULL argument would otherwise "match" every EMPTY record (their
    // pBuffer is 0) and Unlock would be called on NULL.
    if(pBuffer == NULL)
        return;

    for(int i = 0; i < 16; i++)
    {
        if(g_EmuBufferLocks[i].pBuffer == pBuffer)
        {
            pBuffer->Unlock(g_EmuBufferLocks[i].pv1, g_EmuBufferLocks[i].cb1,
                            g_EmuBufferLocks[i].pv2, g_EmuBufferLocks[i].cb2);
            g_EmuBufferLocks[i].pBuffer = 0;
            return;
        }
    }
}

static void EmuBufferRecordLock(XTL::IDirectSoundBuffer* pBuffer, PVOID pv1, DWORD cb1, PVOID pv2, DWORD cb2)
{
    for(int i = 0; i < 16; i++)
    {
        if(g_EmuBufferLocks[i].pBuffer == 0)
        {
            g_EmuBufferLocks[i].pBuffer = pBuffer;
            g_EmuBufferLocks[i].pv1 = pv1;
            g_EmuBufferLocks[i].cb1 = cb1;
            g_EmuBufferLocks[i].pv2 = pv2;
            g_EmuBufferLocks[i].cb2 = cb2;
            return;
        }
    }
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Lock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Lock(
    X_CDirectSoundBuffer* pThis,
    DWORD dwOffset,
    DWORD dwBytes,
    LPVOID* ppvAudioPtr1,
    LPDWORD pdwAudioBytes1,
    LPVOID* ppvAudioPtr2,
    LPDWORD pdwAudioBytes2,
    DWORD dwFlags)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Lock\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwOffset                  : 0x%.08X\n"
               "   dwBytes                   : 0x%.08X\n"
               "   dwFlags                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwOffset, dwBytes, dwFlags);
    }
#endif

    if(IsStaticXboxAdpcmBuffer(pThis))
    {
        if(pThis->EmuDirectSoundBuffer8 == NULL ||
           pThis->EmuXboxAdpcmBuffer == NULL ||
           pThis->EmuGuestBufferBytes == 0 || ppvAudioPtr1 == NULL ||
           pdwAudioBytes1 == NULL)
        {
            return DSERR_INVALIDPARAM;
        }

        HRESULT hRet = CommitStaticXboxAdpcmBuffer(pThis);
        if(FAILED(hRet))
        {
            return hRet;
        }

        if((dwFlags & DSBLOCK_FROMWRITECURSOR) != 0)
        {
            DWORD hostWriteCursor = 0;
            hRet = pThis->EmuDirectSoundBuffer8->GetCurrentPosition(
                NULL, &hostWriteCursor);
            if(FAILED(hRet))
            {
                return hRet;
            }
            dwOffset = pThis->EmuXboxAdpcmPlayStart + StaticXboxAdpcmHostToGuestPosition(
                                                          pThis, hostWriteCursor);
        }
        if((dwFlags & DSBLOCK_ENTIREBUFFER) != 0)
        {
            dwOffset = 0;
            dwBytes = pThis->EmuGuestBufferBytes;
        }

        if(dwBytes == 0 || dwBytes > pThis->EmuGuestBufferBytes)
        {
            return DSERR_INVALIDPARAM;
        }

        dwOffset %= pThis->EmuGuestBufferBytes;
        const DWORD bytesToEnd = pThis->EmuGuestBufferBytes - dwOffset;
        const DWORD firstBytes =
            dwBytes < bytesToEnd ? dwBytes : bytesToEnd;
        const DWORD secondBytes = dwBytes - firstBytes;
        if(secondBytes != 0 &&
           (ppvAudioPtr2 == NULL || pdwAudioBytes2 == NULL))
        {
            return DSERR_INVALIDPARAM;
        }

        *ppvAudioPtr1 = pThis->EmuXboxAdpcmBuffer + dwOffset;
        *pdwAudioBytes1 = firstBytes;
        if(ppvAudioPtr2 != NULL)
        {
            *ppvAudioPtr2 =
                secondBytes != 0 ? pThis->EmuXboxAdpcmBuffer : NULL;
        }
        if(pdwAudioBytes2 != NULL)
        {
            *pdwAudioBytes2 = secondBytes;
        }
        pThis->EmuXboxAdpcmDirty = TRUE;

        if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
        {
            printf("AUDIO| static-buffer-ring-lock this=0x%p offset=0x%lX requested=0x%lX flags=0x%lX result=0x%lX first=0x%p/0x%lX second=0x%p/0x%lX\n",
                   pThis, dwOffset, dwBytes, dwFlags, hRet,
                   *ppvAudioPtr1, *pdwAudioBytes1,
                   ppvAudioPtr2 != NULL ? *ppvAudioPtr2 : NULL,
                   pdwAudioBytes2 != NULL ? *pdwAudioBytes2 : 0);
        }

        return hRet;
    }

    // A buffer whose host creation failed (Xbox-only wave format the host
    // rejects) has no host object. Hand the title writable scratch memory so
    // its ring update proceeds -- that voice stays silent instead of the
    // process dying on a NULL host call. One scratch region per title
    // buffer, and a region is NEVER freed or moved once handed out: the
    // title keeps writing through old lock pointers long after the call.
    if(pThis == NULL || pThis->EmuDirectSoundBuffer8 == NULL)
    {
        struct EmuBufferScratch
        {
            X_CDirectSoundBuffer* pThis;
            BYTE* pMem;
            DWORD dwSize;
        };
        static EmuBufferScratch s_Scratch[32] = { 0 };

        BYTE* pMem = NULL;
        int iFree = -1;

        for(int i = 0; i < 32; i++)
        {
            if(s_Scratch[i].pThis == pThis && s_Scratch[i].dwSize >= dwBytes)
            {
                pMem = s_Scratch[i].pMem;
                break;
            }

            if(iFree < 0 && s_Scratch[i].pThis == NULL)
                iFree = i;
        }

        if(pMem == NULL)
        {
            // New buffer (or one that grew): allocate generously so repeat
            // locks reuse the region; the old region (if any) is deliberately
            // leaked because the title may still write through it. Page
            // allocations (not the CRT heap) with a trailing PAGE_NOACCESS
            // guard: an overrunning writer faults AT the write instead of
            // silently corrupting the host heap.
            DWORD dwAlloc = (dwBytes < 0x10000) ? 0x10000 : ((dwBytes + 0xFFF) & ~0xFFFu);
            pMem = (BYTE*)VirtualAlloc(NULL, dwAlloc + 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);

            if(pMem != NULL)
            {
                DWORD dwOld;
                VirtualProtect(pMem + dwAlloc, 0x1000, PAGE_NOACCESS, &dwOld);
            }

            if(pMem != NULL && iFree >= 0)
            {
                s_Scratch[iFree].pThis = pThis;
                s_Scratch[iFree].pMem = pMem;
                s_Scratch[iFree].dwSize = dwAlloc;
            }
        }

        if(ppvAudioPtr1 != NULL)
            *ppvAudioPtr1 = pMem;
        if(pdwAudioBytes1 != NULL)
            *pdwAudioBytes1 = dwBytes;
        if(ppvAudioPtr2 != NULL)
            *ppvAudioPtr2 = NULL;
        if(pdwAudioBytes2 != NULL)
            *pdwAudioBytes2 = 0;

        return DS_OK;
    }

    // Release the previous host lock on this buffer (guest Unlock is an
    // un-hookable no-op; see EmuBufferLockRecord above).
    EmuBufferUnlockPrevious(pThis->EmuDirectSoundBuffer8);

    // The Xbox and PC lock semantics line up (offset/bytes -> up to two
    // wrap-around regions); flags pass through (FROMWRITECURSOR/ENTIREBUFFER
    // share values).
    HRESULT hRet = pThis->EmuDirectSoundBuffer8->Lock(dwOffset, dwBytes,
                                                      ppvAudioPtr1, pdwAudioBytes1,
                                                      ppvAudioPtr2, pdwAudioBytes2,
                                                      dwFlags);

    if(cxbx::trace::IsEnabled(cxbx::trace::Channel::Audio))
    {
        printf("AUDIO| static-buffer-ring-lock this=0x%p offset=0x%lX requested=0x%lX flags=0x%lX result=0x%lX first=0x%p/0x%lX second=0x%p/0x%lX\n",
               pThis, dwOffset, dwBytes, dwFlags, hRet,
               ppvAudioPtr1 != NULL ? *ppvAudioPtr1 : NULL,
               pdwAudioBytes1 != NULL ? *pdwAudioBytes1 : 0,
               ppvAudioPtr2 != NULL ? *ppvAudioPtr2 : NULL,
               pdwAudioBytes2 != NULL ? *pdwAudioBytes2 : 0);
    }

    if(SUCCEEDED(hRet))
        EmuBufferRecordLock(pThis->EmuDirectSoundBuffer8,
                            *ppvAudioPtr1, *pdwAudioBytes1,
                            ppvAudioPtr2 ? *ppvAudioPtr2 : 0,
                            pdwAudioBytes2 ? *pdwAudioBytes2 : 0);
    else
        EmuWarning("Buffer Lock FAILED");

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Unlock
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Unlock(
    X_CDirectSoundBuffer* pThis,
    LPVOID pvLock1,
    DWORD dwLockSize1,
    LPVOID pvLock2,
    DWORD dwLockSize2)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Unlock\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pvLock1                   : 0x%.08X\n"
               "   dwLockSize1               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pvLock1, dwLockSize1);
    }
#endif

    HRESULT hRet = DS_OK;

    if(IsStaticXboxAdpcmBuffer(pThis))
    {
        hRet = CommitStaticXboxAdpcmBuffer(pThis);
    }
    else if(pThis != NULL && pThis->EmuDirectSoundBuffer8 != NULL)
    {
        hRet = pThis->EmuDirectSoundBuffer8->Unlock(pvLock1, dwLockSize1,
                                                    pvLock2, dwLockSize2);
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetMixBins
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMixBins(
    X_CDirectSoundBuffer* pThis,
    const X_DSMIXBINS* pMixBins)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetMixBins\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pMixBins                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pMixBins);
    }
#endif

    // The assignment is recorded for GetVoiceProperties and decides where
    // the voice is heard: its mixbins' speakers, nowhere for none.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = AssignMixBins(&pThis->EmuMixBins, pMixBins);
        if(SUCCEEDED(hRet))
        {
            ApplyBufferSettingsLocked(pThis);
        }
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetStatus
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_GetStatus(
    X_CDirectSoundBuffer* pThis,
    LPDWORD pdwStatus)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_GetStatus\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pdwStatus                 : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pdwStatus);
    }
#endif

    if(pThis == NULL || pThis->EmuDirectSoundBuffer8 == NULL)
    {
        if(pdwStatus != NULL)
            *pdwStatus = 0;

        return DS_OK;
    }

    if(pThis->EmuPausedStatus && pdwStatus)
    {
        *pdwStatus = pThis->EmuPausedStatus;
        return DS_OK;
    }

    // PLAYING (0x1) and LOOPING (0x4) share values between Xbox and PC.
    HRESULT hRet = pThis->EmuDirectSoundBuffer8->GetStatus(pdwStatus);

    return hRet;
}

// ******************************************************************
// * func: EmuCDirectSound_CommitDeferredSettings
// ******************************************************************
HRESULT WINAPI XTL::EmuCDirectSound_CommitDeferredSettings(
    X_CDirectSound* pThis)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSound_CommitDeferredSettings\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    // Todo: Translate params, then make the PC DirectSound call

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_GetCaps
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_GetCaps(
    LPDIRECTSOUND8 pThis,
    PVOID pDSCaps)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_GetCaps\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pDSCaps                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pDSCaps);
    }
#endif

    // Xbox DSCAPS reports hardware voice/memory headroom. The host mixes in
    // software, so report generous free resources and no memory pressure.
    if(pDSCaps != NULL && !IsBadWritePtr(pDSCaps, 16))
    {
        DWORD* pCaps = (DWORD*)pDSCaps;

        pCaps[0] = 0x100; // dwFree2DBuffers
        pCaps[1] = 0x100; // dwFree3DBuffers
        pCaps[2] = 0x100; // dwFreeBufferSGEs
        pCaps[3] = 0;     // dwMemoryAllocated
    }

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Release
// ******************************************************************
ULONG WINAPI XTL::EmuIDirectSoundBuffer8_Release(
    X_CDirectSoundBuffer* pThis)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Release\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis);
    }
#endif

    ULONG uRet = 0;

    if(ResolveBuffer(pThis) == NULL)
    {
        return 0;
    }

    {
        if(pThis->EmuDirectSoundBuffer8 != NULL)
        {
            CommitStaticXboxAdpcmBuffer(pThis);
            EmuBufferUnlockPrevious(pThis->EmuDirectSoundBuffer8);
            uRet = pThis->EmuDirectSoundBuffer8->Release();

            if(uRet == 0)
            {
                pThis->EmuDirectSoundBuffer8 = NULL;
                ReleaseStaticXboxAdpcmState(pThis);
            }
        }
        else
        {
            ReleaseStaticXboxAdpcmState(pThis);
        }

        if(uRet == 0)
        {
            XTL::X_CDirectSoundBuffer* pOutput = OutputBufferOf(pThis->EmuMixBins.output);
            if(pOutput != NULL)
            {
                DisconnectVoice(&pThis->EmuRoute, pOutput);
            }
            pThis->EmuMixBins.output = NULL;

            XTL::X_DSRoutedVoice* pRoute = pThis->EmuSources;
            while(pRoute != NULL)
            {
                XTL::X_DSRoutedVoice* pNext = pRoute->Next;
                if(pRoute->Buffer != NULL)
                {
                    XTL::X_CDirectSoundBuffer* pSource = ResolveBuffer(pRoute->Buffer);
                    if(pSource != NULL)
                    {
                        cxbx::audio::SetOutputBuffer(pSource->EmuMixBins, nullptr);
                        ApplyBufferVoiceStateLocked(pSource);
                    }
                }
                else if(pRoute->Stream != NULL)
                {
                    XTL::X_CDirectSoundStream* pStream = ResolveStream(pRoute->Stream);
                    if(pStream != NULL)
                    {
                        cxbx::audio::SetOutputBuffer(pStream->EmuMixBins, nullptr);
                        ApplyStreamVoiceStateLocked(pStream);
                        pStream->EmuRoute.Next = NULL;
                    }
                }
                pRoute->Next = NULL;
                pRoute = pNext;
            }
            pThis->EmuSources = NULL;
            pThis->EmuRoute.Next = NULL;
            pThis->EmuRoute.Buffer = NULL;
            pThis->EmuRoute.Stream = NULL;
            UnregisterBuffer(pThis);
            delete pThis;
        }
    }

    return uRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetMixBinVolumes
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMixBinVolumes(
    X_CDirectSoundBuffer* pThis,
    const X_DSMIXBINS* pMixBins)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetMixBinVolumes\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pMixBins                  : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pMixBins);
    }
#endif

    // The volumes are recorded for GetVoiceProperties and attenuate the
    // voice on their mixbins.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = SetMixBinVolumes(&pThis->EmuMixBins, pMixBins);
        if(SUCCEEDED(hRet))
        {
            ApplyBufferSettingsLocked(pThis);
        }
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetFrequency
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetFrequency(
    X_CDirectSoundBuffer* pThis,
    DWORD dwFrequency)
{
    const HostAudioScope hostScope;
    const RoutingLock routingLock;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetFrequency\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwFrequency               : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwFrequency);
    }
#endif

    // "Internally, SetFrequency calls SetPitch": the pitch of the rate given,
    // or of the buffer's format for 0.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        const WAVEFORMATEX* pFormat = GetStaticBufferFormat(pThis);
        hRet = SetVoicePitch(
            &pThis->EmuMixBins,
            cxbx::audio::CalculatePitch(dwFrequency != 0
                                            ? dwFrequency
                                            : (pFormat != NULL ? pFormat->nSamplesPerSec : 0)));
        ApplyBufferSettingsLocked(pThis);
    }

    return hRet;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetConeAngles
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetConeAngles(
    X_CDirectSoundBuffer* pThis,
    DWORD dwInsideConeAngle,
    DWORD dwOutsideConeAngle,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetConeAngles\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwInsideConeAngle         : 0x%.08X\n"
               "   dwOutsideConeAngle        : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwInsideConeAngle, dwOutsideConeAngle, dwApply);
    }
#endif

    // Deferred 3D voice parameter; no host equivalent on the stereo path.

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetI3DL2Source
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetI3DL2Source(
    X_CDirectSoundBuffer* pThis,
    LPVOID pds3db,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetI3DL2Source\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   pds3db                    : 0x%.08X\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, pds3db, dwApply);
    }
#endif

    // I3DL2 reverb source parameters; the host path has no DSP to feed.

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundBuffer_SetDeferred3dVector
// ******************************************************************
// Shared accept-and-ignore body for the byte-identical @20 buffer wrappers
// SetPosition / SetVelocity / SetConeOrientation (x,y,z + dwApply). The
// OOVPA_FLAG_PATCH_ALL entry routes every twin here.
HRESULT WINAPI XTL::EmuCDirectSoundBuffer_SetDeferred3dVector(
    X_CDirectSoundBuffer* pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundBuffer_SetDeferred3dVector\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

// ******************************************************************
// * func: EmuCDirectSoundBuffer_SetDeferred3dParam
// ******************************************************************
// Shared accept-and-ignore body for the byte-identical @12 buffer wrappers
// (SetMaxDistance / SetMinDistance / SetDistanceFactor / SetDopplerFactor /
// SetRolloffFactor and the SetConeOutsideVolume shape). Two dword-sized
// arguments; the float ones arrive bit-cast, which an ignore body never reads.
HRESULT WINAPI XTL::EmuCDirectSoundBuffer_SetDeferred3dParam(
    X_CDirectSoundBuffer* pThis,
    DWORD dwArg1,
    DWORD dwArg2)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSoundBuffer_SetDeferred3dParam\n"
               "(\n"
               "   pThis                     : 0x%.08X\n"
               "   dwArg1                    : 0x%.08X\n"
               "   dwArg2                    : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pThis, dwArg1, dwArg2);
    }
#endif

    EmuSwapFS(); // XBox FS

    return DS_OK;
}
