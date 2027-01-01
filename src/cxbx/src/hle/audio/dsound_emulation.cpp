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
#define _XBOXKRNL_LOCAL_

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
};

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <new>
#include <utility>

#include "emulation_runtime.h"
#include "win32/native_file.h"
#include "../runtime/runtime_options.h"
#include "fs_emulation.h"
#include "stable_page_buffers.h"
#include "guest_memory_range.h"
#include "core/dsound_voice_model.h"
#include "core/pcm_converter.h"
#include "core/xbox_adpcm_decoder.h"
#include "core/trace.h"
#include "core/software_audio_buffer.h"
#include "core/audio_output.h"

// ******************************************************************
// * prevent name collisions
// ******************************************************************
#include "dsound_voice.h"
#include "dsp_effect_image.h"
#include "dsound_buffer.h"
#include "dsound_stream.h"
#include "dsound_stream_registry.h"

namespace XTL
{
#include "dsound_null_host.h"
}

#include "runtime_resource_ids.gen.h"
#include "static_buffer_upload.h"
#include "static_adpcm.h"

static cxbx::dsound::StaticAdpcmBuffers g_StaticAdpcm;
using cxbx::dsound::CacheStaticBufferFormat;
using cxbx::dsound::ConfigureAdpcmHostFormat;
using cxbx::dsound::GetStaticBufferFormat;
using cxbx::dsound::IsStaticXboxAdpcmBuffer;
using cxbx::dsound::kStaticBufferWaveFormatCapacity;

#include <clocale>

// ******************************************************************
// * Static Variable(s)
// ******************************************************************
static XTL::LPDIRECTSOUND8 g_pDSound8 = NULL;


namespace
{
constexpr DWORD kStreamBufferMinimumBytes = 64 * 1024;
constexpr DWORD kStreamBufferMaximumBytes = 4 * 1024 * 1024;
constexpr DWORD kStreamMaximumPackets = 1024;
constexpr DWORD kXmoStatusAcceptInput = 0x00000001;
constexpr DWORD kDsStreamStatusPlaying = 0x00010000;
constexpr DWORD kDsStreamStatusPaused = 0x00020000;
constexpr DWORD kDsStreamStatusStarved = 0x00040000;
constexpr DWORD kDsStreamPauseResume = 0;
constexpr DWORD kDsStreamPausePause = 1;
constexpr DWORD kDsStreamPauseSynchPlayback = 2;
constexpr DWORD kDsStreamPauseNoActivate = 3;
constexpr DWORD kDsoundNotificationLimit = 1024;
// IDirectSoundBuffer::Play flags of the Xbox, by value; the host has
// DSBPLAY_LOOPING only.
constexpr DWORD kXbPlayFromStart = 0x00000002;
constexpr DWORD kXbPlaySynchPlayback = 0x00000004;

using cxbx::audio::UploadPcmRegion;

HRESULT UploadStaticXboxAdpcmRegion(XTL::X_CDirectSoundBuffer* buffer,
                                    XTL::IDirectSoundBuffer* host,
                                    DWORD start, DWORD length, DWORD hostBytes)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    if(format == NULL || format->wFormatTag != cxbx::dsound::kWaveFormatXboxAdpcm ||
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
           format->nChannels, buffer->EmuXboxAdpcmDecodedBuffer, hostBytes,
           buffer->EmuGuestAdpcmBank ? cxbx::audio::InvalidAdpcmBlock::Silence : cxbx::audio::InvalidAdpcmBlock::Reject))
    {
        return DSERR_BADFORMAT;
    }

    return UploadPcmRegion(host, buffer->EmuXboxAdpcmDecodedBuffer, hostBytes);
}

// Streaming voices refill their guest-owned ring directly between cursor
// polls. Mirror the next complete quarter beyond the host write cursor,
// once per crossing, without touching the part already queued for output.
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
    if(EmuIsReadableMemoryRange(data, chunk) && SUCCEEDED(UploadPcmRegion(host, data, chunk, offset)))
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

    if(buffer->EmuGuestAdpcmBank &&
       !EmuReadMemory(buffer->EmuGuestAdpcmBank, buffer->EmuXboxAdpcmBuffer, buffer->EmuGuestBufferBytes))
    {
        return DSERR_INVALIDPARAM;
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

namespace
{
template <typename Upload>
HRESULT ReplaceStaticVoice(XTL::X_CDirectSoundBuffer& voice, const XTL::DSBUFFERDESC& descriptor,
                           WORD channels, Upload upload)
{
    XTL::IDirectSoundBuffer* candidate = nullptr;
    HRESULT result = g_pDSound8->CreateSoundBuffer(&descriptor, &candidate, nullptr);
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
        result = cxbx::dsound::RestoreNotifications(candidate, *voice.EmuNotifications, descriptor.dwBufferBytes);
    }
    if(FAILED(result))
    {
        return result;
    }
    cxbx::dsound::ApplyVoiceState(candidate, voice.EmuMixBins, channels);
    if(auto* previous = voice.EmuDirectSoundBuffer8)
    {
        previous->Release();
    }
    voice.EmuDirectSoundBuffer8 = replacement.release();
    voice.EmuBufferBytes = descriptor.dwBufferBytes;
    return DS_OK;
}

} // namespace

namespace
{
cxbx::dsound::StreamRegistry<XTL::X_DSoundStreamState> g_DSoundStreams;

// Registry of HLE-created static buffers. Audio wrappers only accept object
// pointers that come from this registry instead of trusting a guest pointer.
std::shared_mutex g_DSoundBufferListLock;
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
std::mutex g_DSoundVoiceRoutingLock;

struct ListenerSettings
{
    cxbx::audio::Vector3 position{};
    cxbx::audio::Vector3 velocity{};
    cxbx::audio::Vector3 front{ 0, 0, 1 };
    cxbx::audio::Vector3 up{ 0, 1, 0 };
    float distanceFactor = 1.0f;
    float rolloff = 1.0f;
    float dopplerFactor = 1.0f;

    bool operator==(const ListenerSettings&) const = default;
};

ListenerSettings g_Listener;
ListenerSettings g_PendingListener;
constexpr DWORD kXboxMuteAtMaxDistance = 0x00020000;

void RegisterBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL)
    {
        return;
    }

    const std::lock_guard listLock(g_DSoundBufferListLock);
    buffer->EmuRegistryNext = g_DSoundBuffers;
    g_DSoundBuffers = buffer;
}

void UnregisterBuffer(XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL)
    {
        return;
    }

    const std::lock_guard listLock(g_DSoundBufferListLock);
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
}

XTL::X_CDirectSoundBuffer* ResolveBuffer(const void* bufferPointer)
{
    if(bufferPointer == NULL)
    {
        return NULL;
    }

    XTL::X_CDirectSoundBuffer* result = NULL;
    const std::shared_lock listLock(g_DSoundBufferListLock);
    for(XTL::X_CDirectSoundBuffer* buffer = g_DSoundBuffers; buffer != NULL;
        buffer = buffer->EmuRegistryNext)
    {
        if(buffer == bufferPointer)
        {
            result = buffer;
            break;
        }
    }
    return result;
}

HRESULT EnsureDirectSoundDevice()
{
    if(g_pDSound8 != nullptr)
    {
        return DS_OK;
    }

    using namespace cxbx::audio;
    // Keep the same software buffers through a temporary endpoint loss.
    if(StartAudioOutput(SoftwareAudioBuffer::MixAll) || HasAudioMixer())
    {
        g_pDSound8 = XTL::CreateSoftwareHostDevice(PlaybackTicks);
    }
    else
    {
        g_pDSound8 = XTL::CreateNullHostDevice();
        static std::atomic_bool notified{};
        if(!notified.exchange(true))
        {
            printf("EmuDSound: the host cannot play sound, continuing silently\n");
        }
    }
    return g_pDSound8 ? DS_OK : DSERR_OUTOFMEMORY;
}

XTL::X_CDirectSoundStream* ResolveStream(const void* streamPointer)
{
    return g_DSoundStreams.Resolve(streamPointer);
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

// IDirectSoundBuffer::SetOutputBuffer and IDirectSoundStream::SetOutputBuffer
// for a voice whose link is `pRoute`. CDirectSoundVoice::SetOutputBuffer
// disconnects the voice from the buffer it played into, records the new one
// in its settings, and connects the voice to that one. Caller holds the routing lock
// and has validated pOutput with ResolveBuffer.
void SetVoiceOutputBuffer(XTL::X_DSRoutedVoice* pRoute, XTL::X_DSMixBinState* pState,
                          XTL::X_CDirectSoundBuffer* pOutput)
{
    XTL::X_CDirectSoundBuffer* pPrevious = OutputBufferOf(pState->output);
    cxbx::dsound::RouteVoice(pRoute, pState, pPrevious, pOutput);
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
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundBuffer* pOutput = OutputBufferOf(stream->EmuMixBins.output);
        if(pOutput != NULL)
        {
            cxbx::dsound::DisconnectVoice(&stream->EmuRoute, pOutput);
        }
        stream->EmuMixBins.output = NULL;
        stream->EmuRoute.Next = NULL;
    }

    stream->EmuState = NULL;
    cxbx::dsound::StopPolling(state);
    cxbx::dsound::FlushStream(state, false);

    if(state->HostBuffer != NULL)
    {
        state->HostBuffer->Release();
    }

    delete[] state->Packets;
    delete state;
    delete stream;
}

ULONG ReleaseStreamReference(XTL::X_CDirectSoundStream* stream)
{
    const LONG count = g_DSoundStreams.Release(stream->EmuState);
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
HRESULT ConfigureStreamBuffer(XTL::X_DSoundStreamState* state,
                              const WAVEFORMATEX* format)
{
    if(state->PacketCount != 0)
    {
        return DSERR_INVALIDCALL;
    }
    if(format == nullptr || !EmuIsReadableMemoryRange(format, sizeof(*format)) ||
       format->cbSize > 256 || !EmuIsReadableMemoryRange(format, sizeof(*format) + format->cbSize))
    {
        return DSERR_INVALIDPARAM;
    }

    WAVEFORMATEX hostFormat = *format;
    const bool adpcm = format->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm;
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
    const HRESULT result = g_pDSound8->CreateSoundBuffer(&descriptor, &replacement, nullptr);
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
    cxbx::dsound::ResetStoppedStream(state);
    return DS_OK;
}

HRESULT CreateHostStream(const XTL::X_DSSTREAMDESC* descriptor, XTL::X_CDirectSoundStream** streamOut)
{
    if(streamOut == NULL || !EmuIsWritableMemoryRange(streamOut, sizeof(*streamOut)))
    {
        return E_INVALIDARG;
    }

    *streamOut = NULL;
    if(descriptor == NULL || !EmuIsReadableMemoryRange(descriptor, sizeof(*descriptor)) ||
       descriptor->lpwfxFormat == NULL ||
       !EmuIsReadableMemoryRange(descriptor->lpwfxFormat, sizeof(WAVEFORMATEX)))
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

    XTL::X_CDirectSoundStream* stream = new(std::nothrow) XTL::X_CDirectSoundStream{};
    XTL::X_DSoundStreamState* state = new(std::nothrow) XTL::X_DSoundStreamState{};
    XTL::StreamPacket* packets = new(std::nothrow) XTL::StreamPacket[packetCapacity];
    if(stream == NULL || state == NULL || packets == NULL)
    {
        delete stream;
        delete state;
        delete[] packets;
        return E_OUTOFMEMORY;
    }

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
    result = ConfigureStreamBuffer(state, descriptor->lpwfxFormat);
    if(FAILED(result))
    {
        delete stream;
        delete state;
        delete[] packets;
        return result;
    }

    stream->EmuState = state;
    stream->EmuMixBins.flags = descriptor->dwFlags;
    stream->EmuMixBins.channels = state->Format.nChannels;
    stream->EmuMixBins.pitch = cxbx::audio::CalculatePitch(state->Format.nSamplesPerSec);
    stream->EmuMixBins.headroom = cxbx::audio::DefaultHeadroom(descriptor->dwFlags);
    cxbx::dsound::AssignMixBins(&stream->EmuMixBins, descriptor->lpMixBins);
    cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
    g_DSoundStreams.Register(state);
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
    return volumesOnly ? cxbx::dsound::SetMixBinVolumes(state, bins) : cxbx::dsound::AssignMixBins(state, bins);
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
               "   pguidDeviceId             : 0x%p\n"
               "   ppDirectSound             : 0x%p\n"
               "   pUnknown                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pguidDeviceId, ppDirectSound, pUnknown);
    }
#endif

    // Xbox DirectSound is a process singleton. Hand back the existing host
    // device (AddRef'd) rather than leaking a second one -- XMV video decode
    // calls DirectSoundCreate every frame for A/V pacing, and a title that owns
    // the device must not have it clobbered/released out from under it.
    HRESULT hRet = DS_OK;

    if(ppDirectSound == NULL || !EmuIsWritableMemoryRange(ppDirectSound, sizeof(*ppDirectSound)))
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuDirectSoundCreateBuffer\n"
               "(\n"
               "   pdsbd                     : 0x%p\n"
               "   ppBuffer                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pdsbd, ppBuffer);
    }
#endif

    DSBUFFERDESC DSBufferDesc;
    WAVEFORMATEX hostFormat = {};

    if(ppBuffer == NULL || !EmuIsWritableMemoryRange(ppBuffer, sizeof(*ppBuffer)))
    {
        return DSERR_INVALIDPARAM;
    }
    *ppBuffer = NULL;
    if(pdsbd == NULL || !EmuIsReadableMemoryRange(pdsbd, sizeof(*pdsbd)))
    {
        return DSERR_INVALIDPARAM;
    }
    if(pdsbd->lpwfxFormat != NULL)
    {
        if(!EmuIsReadableMemoryRange(pdsbd->lpwfxFormat, sizeof(WAVEFORMATEX)))
        {
            return DSERR_BADFORMAT;
        }
        const DWORD formatBytes = sizeof(WAVEFORMATEX) + pdsbd->lpwfxFormat->cbSize;
        if(formatBytes > kStaticBufferWaveFormatCapacity ||
           !EmuIsReadableMemoryRange(pdsbd->lpwfxFormat, formatBytes))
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
        const DWORD dwAcceptableMask = cxbx::dsound::kXbVoiceCtrl3D | kXboxMuteAtMaxDistance | 0x00000020u | 0x00000080u |
                                       0x00000100 | cxbx::dsound::kXbBufferLocDefer |
                                       cxbx::audio::VoiceInternal3D | cxbx::audio::VoiceExternalData;
        const DWORD dwHostFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN |
                                  DSBCAPS_CTRLFREQUENCY | DSBCAPS_CTRLPOSITIONNOTIFY |
                                  DSBCAPS_GETCURRENTPOSITION2 | DSBCAPS_GLOBALFOCUS |
                                  (pdsbd->dwFlags & cxbx::dsound::kXbBufferLocDefer);
        // The Xbox submix destinations: DSBCAPS_MIXIN, DSBCAPS_FXIN and
        // DSBCAPS_FXIN2 name buffers that only receive other voices' output
        // through SetOutputBuffer. Host DirectSound has no such flags: they
        // exist as ordinary host buffers that are never played, and the
        // voices routed into them play by their settings instead.
        const DWORD dwSubmixFlags = pdsbd->dwFlags & (cxbx::dsound::kXbVoiceMixin | cxbx::dsound::kXbBufferFxIn | cxbx::dsound::kXbBufferFxIn2);

        if(pdsbd->dwFlags & (~(dwAcceptableMask | cxbx::dsound::kXbVoiceMixin | cxbx::dsound::kXbBufferFxIn | cxbx::dsound::kXbBufferFxIn2)))
        {
            static int s_UnsupportedFlagWarnings = 0;
            if(s_UnsupportedFlagWarnings++ < 16)
            {
                printf("*Warning* use of unsupported pdsbd->dwFlags mask(s) (0x%.8lX)\n",
                       pdsbd->dwFlags & (~(dwAcceptableMask | cxbx::dsound::kXbVoiceMixin | cxbx::dsound::kXbBufferFxIn | cxbx::dsound::kXbBufferFxIn2)));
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
        if(pdsbd->lpwfxFormat != NULL && pdsbd->lpwfxFormat->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm)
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
        (pdsbd->dwFlags & (cxbx::dsound::kXbVoiceMixin | cxbx::dsound::kXbBufferFxIn | cxbx::dsound::kXbBufferFxIn2)) != 0;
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
        (pdsbd->dwFlags & (cxbx::dsound::kXbBufferFxIn | cxbx::dsound::kXbBufferFxIn2)) != 0 ? pdsbd->dwInputMixBin
        : bSubmixDestination                                                                 ? X_DSMIXBIN_SUBMIX
                                                                                             : 0;
    cxbx::dsound::AssignMixBins(&buffer->EmuMixBins,
                                (pdsbd->dwFlags & cxbx::dsound::kXbBufferDefaultMixBins) != 0 ? NULL : pdsbd->lpMixBins);

    HRESULT hRet = EnsureDirectSoundDevice();
    if(FAILED(hRet))
    {
        return hRet;
    }
    hRet = g_pDSound8->CreateSoundBuffer(&DSBufferDesc, &buffer->EmuDirectSoundBuffer8, nullptr);

    if(FAILED(hRet))
    {
        EmuWarning("CreateSoundBuffer FAILED");
    }
    else if(IsStaticXboxAdpcmBuffer(buffer.get()) &&
            pdsbd->dwBufferBytes != 0)
    {
        std::unique_ptr<std::uint8_t[]> encodedBuffer;
        std::unique_ptr<std::uint8_t[]> decodedBuffer;
        if(!cxbx::dsound::StaticAdpcmBuffers::Allocate(
               pdsbd->dwBufferBytes, pdsbd->lpwfxFormat->nChannels,
               encodedBuffer, decodedBuffer))
        {
            buffer->EmuDirectSoundBuffer8->Release();
            hRet = E_OUTOFMEMORY;
        }
        else
        {
            g_StaticAdpcm.Install(
                buffer.get(), pdsbd->dwBufferBytes, std::move(encodedBuffer),
                std::move(decodedBuffer), true);
        }
    }

    if(SUCCEEDED(hRet))
    {
        cxbx::dsound::ApplyVoiceState(buffer->EmuDirectSoundBuffer8, buffer->EmuMixBins,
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
               "   pdssd                     : 0x%p\n"
               "   ppStream                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pdssd, ppStream);
    }
#endif

    HRESULT hRet = CreateHostStream(pdssd, ppStream);

#ifdef _DEBUG_TRACE
    if(pdssd != NULL && pdssd->lpwfxFormat != NULL)
    {
        printf("EmuDSound: stream format tag=0x%.04X channels=%u rate=%lu bits=%u packet_cap=%lu result=0x%.8lX\n",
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
               "   pThis                     : 0x%p\n"
               "   pdssd                     : 0x%p\n"
               "   ppStream                  : 0x%p\n"
               "   pUnknown                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pdssd, ppStream, pUnknown);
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
               "   pThis                     : 0x%p\n"
               "   pdssd                     : 0x%p\n"
               "   ppBuffer                  : 0x%p\n"
               "   pUnknown                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pdssd, ppBuffer, pUnknown);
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
               "   pThis                     : 0x%p\n"
               "   lVolume                   : %ld\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, lVolume);
    }
#endif

    HRESULT hRet = E_INVALIDARG;
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            X_DSoundStreamState* state = stream->EmuState;
            const std::lock_guard streamLock(state->Lock);
            // The voice volume attenuates every mixbin the voice is on.
            stream->EmuMixBins.volume = lVolume;
            cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
            hRet = DS_OK;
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
               "   pThis                     : 0x%p\n"
               "   fRolloffFactor            : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fRolloffFactor, dwApply);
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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    ULONG count = 0;
    if(stream != NULL)
    {
        count = static_cast<ULONG>(g_DSoundStreams.AddRef(stream));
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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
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
               "   pThis                     : 0x%p\n"
               "   pInputBuffer              : 0x%p\n"
               "   pOutputBuffer             : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pInputBuffer, pOutputBuffer);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL || pInputBuffer == NULL || pInputBuffer->pvBuffer == NULL || pOutputBuffer != NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    g_DSoundStreams.AddRef(stream);
    X_DSoundStreamState* state = stream->EmuState;
    cxbx::dsound::PumpStream(state);

    const HRESULT hRet = cxbx::dsound::SubmitStreamPacket(state, pInputBuffer);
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
    {
        const std::lock_guard streamLock(state->Lock);
        pInfo->dwInputSize = state->Format.nBlockAlign;
    }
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

    g_DSoundStreams.AddRef(stream);
    X_DSoundStreamState* state = stream->EmuState;
    cxbx::dsound::PumpStream(state);

    {
        const std::lock_guard streamLock(state->Lock);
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
    }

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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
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
               "   pStream                   : 0x%p\n"
               "   dwPause                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pStream, dwPause);
    }
#endif

    X_CDirectSoundStream* stream = ResolveStream(pStream);
    if(stream == NULL || stream->EmuState == NULL || dwPause > kDsStreamPauseNoActivate)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    g_DSoundStreams.AddRef(stream);
    X_DSoundStreamState* state = stream->EmuState;
    cxbx::dsound::PumpStream(state);

    HRESULT hRet = DS_OK;
    {
        const std::lock_guard streamLock(state->Lock);
        switch(dwPause)
        {
            case kDsStreamPausePause:
            case kDsStreamPauseSynchPlayback:
            case kDsStreamPauseNoActivate:
                hRet = state->HostBuffer->Stop();
                if(SUCCEEDED(hRet))
                {
                    state->Paused = true;
                    state->Synchronized = dwPause == kDsStreamPauseSynchPlayback;
                }
                break;

            case kDsStreamPauseResume:
                state->Paused = false;
                state->Synchronized = false;
                hRet = cxbx::dsound::StartStreamPlaybackLocked(state);
                break;
        }
    }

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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
    }
#endif

    ULONG uRet = pThis->Release();

    // Drop the singleton cache once the host device is really gone, so a later
    // DirectSoundCreate re-creates it instead of handing back a freed pointer.
    if(uRet == 0 && pThis == g_pDSound8)
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        g_pDSound8 = NULL;
        g_Listener = {};
        g_PendingListener = {};
    }

    EmuSwapFS(); // XBox FS

    return uRet;
}

namespace
{
constexpr DWORD kXboxBufferPaused = 2;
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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
    }
#endif

    HRESULT hRet = DS_OK;

    const auto startSynchronized = [&](X_DSoundStreamState* state)
    {
        const std::lock_guard streamLock(state->Lock);
        if(state->Synchronized)
        {
            state->Synchronized = false;
            state->Paused = false;

            const HRESULT streamResult = cxbx::dsound::StartStreamPlaybackLocked(state);
            if(FAILED(streamResult) && SUCCEEDED(hRet))
            {
                hRet = streamResult;
            }
        }
    };
    g_DSoundStreams.ForEachLocked(startSynchronized);

    {
        const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
        const std::shared_lock listLock(g_DSoundBufferListLock);
        for(auto* buffer = g_DSoundBuffers; buffer; buffer = buffer->EmuRegistryNext)
        {
            if(buffer->EmuSynchPlayback)
            {
                const HRESULT result = cxbx::dsound::ResumeBuffer(*buffer);
                if(FAILED(result) && SUCCEEDED(hRet))
                {
                    hRet = result;
                }
            }
        }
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
               "   pThis                     : 0x%p\n"
               "   pOutputLevels             : 0x%p\n"
               "   fResetPeakValues          : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pOutputLevels, fResetPeakValues);
    }
#endif

    if(pOutputLevels != NULL)
    {
        ZeroMemory(pOutputLevels, 16 * sizeof(DWORD));
    }

    EmuSwapFS(); // XBox FS

    return DS_OK;
}

static std::mutex g_DspEffectImageMutex;
static std::shared_ptr<cxbx::audio::DspEffectImage> g_DspEffectImage;

static HRESULT DownloadDspEffectImage(const void* data, DWORD size, PVOID* ppImageDesc)
{
    if(ppImageDesc != nullptr)
    {
        if(!EmuIsWritableMemoryRange(ppImageDesc, sizeof(*ppImageDesc)))
        {
            return DSERR_INVALIDPARAM;
        }
        *ppImageDesc = nullptr;
    }
    if(data == nullptr || size == 0 || !EmuIsReadableMemoryRange(data, size))
    {
        return DSERR_INVALIDPARAM;
    }

    auto image = cxbx::audio::DspEffectImage::Parse(static_cast<const std::uint8_t*>(data), size);
    if(image == nullptr)
    {
        return DSERR_INVALIDPARAM;
    }

    const std::lock_guard lock(g_DspEffectImageMutex);
    g_DspEffectImage = std::move(image);
    if(ppImageDesc != nullptr)
    {
        *ppImageDesc = g_DspEffectImage->Descriptor();
    }
    return S_OK;
}

static bool OpenDspEffectImageFile(const char* path, cxbx::platform::ReadOnlyFileView& view)
{
    EmuSwapFS(); // Xbox FS for the guest file API
    const auto length = static_cast<WORD>(strlen(path));
    xboxkrnl::STRING name{};
    name.Length = length;
    name.MaximumLength = length;
    name.Buffer = const_cast<char*>(path);
    xboxkrnl::OBJECT_ATTRIBUTES attributes{};
    attributes.ObjectName = &name;

    HANDLE file = nullptr;
    xboxkrnl::IO_STATUS_BLOCK status{};
    const NTSTATUS createStatus = xboxkrnl::NtCreateFile(
        &file, GENERIC_READ, &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL,
        FILE_SHARE_READ, FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    EmuSwapFS(); // Win2k/XP FS
    if(FAILED(createStatus))
    {
        return false;
    }

    const bool opened = view.Open(file, 0);
    EmuSwapFS(); // Xbox FS for the guest file API
    xboxkrnl::NtClose(file);
    EmuSwapFS(); // Win2k/XP FS
    return opened;
}

static HRESULT DownloadDspEffectImageSection(const char* name, PVOID* ppImageDesc)
{
    if(g_pXbeHeader == nullptr || g_pXbeHeader->dwSectionHeadersAddr == 0)
    {
        return DSERR_INVALIDPARAM;
    }
    const auto* sections = reinterpret_cast<const Xbe::SectionHeader*>(g_pXbeHeader->dwSectionHeadersAddr);
    for(uint32 index = 0; index < g_pXbeHeader->dwSections; ++index)
    {
        const auto& section = sections[index];
        const char* sectionName = reinterpret_cast<const char*>(section.dwSectionNameAddr);
        if(sectionName != nullptr && _stricmp(sectionName, name) == 0)
        {
            return DownloadDspEffectImage(
                reinterpret_cast<const void*>(section.dwVirtualAddr), section.dwVirtualSize, ppImageDesc);
        }
    }
    return DSERR_INVALIDPARAM;
}

// ******************************************************************
// * func: EmuIDirectSound8_DownloadEffectsImage
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_DownloadEffectsImage(
    LPDIRECTSOUND8 pThis,
    LPCVOID pvImageBuffer,
    DWORD dwImageSize,
    PVOID pImageLoc,   // Effect indices have meaning only to the guest DSP
    PVOID* ppImageDesc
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
               "   pThis                     : 0x%p\n"
               "   pvImageBuffer             : 0x%p\n"
               "   dwImageSize               : 0x%.8lX\n"
               "   pImageLoc                 : 0x%p\n"
               "   ppImageDesc               : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pvImageBuffer, dwImageSize, pImageLoc, ppImageDesc);
    }
#endif

    if(pThis == nullptr)
    {
        EmuSwapFS(); // XBox FS
        return DSERR_INVALIDPARAM;
    }
    const HRESULT result = DownloadDspEffectImage(pvImageBuffer, dwImageSize, ppImageDesc);

    EmuSwapFS(); // XBox FS

    return result;
}

HRESULT WINAPI XTL::EmuIDirectSound8_EnableHeadphones(LPDIRECTSOUND8 device, BOOL enabled)
{
    (void)enabled;
    return device != nullptr ? DS_OK : DSERR_INVALIDPARAM;
}

HRESULT WINAPI XTL::EmuIDirectSound8_GetEffectData(
    LPDIRECTSOUND8 device, DWORD effectIndex, DWORD offset, LPVOID data, DWORD size)
{
    if(device == nullptr || (size != 0 && !EmuIsWritableMemoryRange(data, size)))
    {
        return DSERR_INVALIDPARAM;
    }
    const std::lock_guard lock(g_DspEffectImageMutex);
    if(g_DspEffectImage == nullptr ||
       !g_DspEffectImage->ReadEffectData(effectIndex, offset, data, size))
    {
        return DSERR_INVALIDPARAM;
    }
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSound8_CommitEffectData(LPDIRECTSOUND8 device)
{
    // Effect data already lives in guest-readable storage; there is no DSP write queue.
    return device != nullptr ? DS_OK : DSERR_INVALIDPARAM;
}

HRESULT WINAPI XTL::EmuIDirectSound8_SetEffectData(
    LPDIRECTSOUND8 device, DWORD effectIndex, DWORD offset, LPCVOID data, DWORD size, DWORD apply)
{
    if(device == nullptr || (size != 0 && !EmuIsReadableMemoryRange(data, size)) ||
       size > MAXDWORD - offset || apply > 1)
    {
        return DSERR_INVALIDPARAM;
    }
    const std::lock_guard lock(g_DspEffectImageMutex);
    if(g_DspEffectImage != nullptr &&
       !g_DspEffectImage->WriteEffectData(effectIndex, offset, data, size))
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
               "   pThis                     : 0x%p\n"
               "   dwHeadroom                : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwHeadroom);
    }
#endif

    // "The values for SetHeadroom and SetVolume are additive": a voice plays
    // at mixbin volume + volume - headroom.
    HRESULT hRet = DSERR_INVALIDPARAM;
    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream != NULL && stream->EmuState != NULL)
    {
        X_DSoundStreamState* state = stream->EmuState;
        const std::lock_guard streamLock(state->Lock);
        stream->EmuMixBins.headroom =
            dwHeadroom > 0x7FFFFFFFu ? 0x7FFFFFFF : static_cast<LONG>(dwHeadroom);
        cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
        hRet = DS_OK;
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
               "   pThis                     : 0x%p\n"
               "   dwInsideConeAngle         : 0x%.8lX\n"
               "   dwOutsideConeAngle        : 0x%.8lX\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwInsideConeAngle, dwOutsideConeAngle, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   lConeOutsideVolume        : %ld\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, lConeOutsideVolume, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   pUnknown                  : 0x%p\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pUnknown, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   fMaxDistance              : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fMaxDistance, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   fMinDistance              : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fMinDistance, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   dwFrequency               : %lu\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwFrequency);
    }
#endif

    // "Internally, SetFrequency calls SetPitch": the pitch of the rate given,
    // or of the stream's format for 0.
    HRESULT hRet = DSERR_INVALIDPARAM;
    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream != NULL && stream->EmuState != NULL)
    {
        X_DSoundStreamState* state = stream->EmuState;
        const std::lock_guard streamLock(state->Lock);
        hRet = cxbx::dsound::SetVoicePitch(
            &stream->EmuMixBins,
            cxbx::audio::CalculatePitch(dwFrequency != 0 ? dwFrequency
                                                         : state->Format.nSamplesPerSec));
        cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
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
               "   pThis                     : 0x%p\n"
               "   pds3db                    : 0x%p\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pds3db, dwApply);
    }
#endif

    // TODO: Actually implement this

    EmuSwapFS(); // XBox FS

    return S_OK;
}

static void ApplyBufferSettingsLocked(XTL::X_CDirectSoundBuffer* buffer);

namespace
{
void RefreshSourceLocked(XTL::X_CDirectSoundBuffer& buffer)
{
    auto& voice = buffer.EmuMixBins;
    if(!buffer.EmuSourceActive || voice.hasSpatialFrame)
    {
        return;
    }

    cxbx::audio::Listener3D listener{};
    listener.position = g_Listener.position;
    listener.velocity = g_Listener.velocity;
    listener.front = g_Listener.front;
    listener.up = g_Listener.up;
    listener.rolloffFactor = g_Listener.rolloff;
    listener.distanceFactor = g_Listener.distanceFactor;
    listener.dopplerFactor = g_Listener.dopplerFactor;

    cxbx::audio::Source3D source{};
    source.position = buffer.EmuSource.position;
    source.minimum = buffer.EmuSource.minimum;
    source.maximum = buffer.EmuSource.maximum;
    source.rolloffFactor = buffer.EmuSource.rolloff;
    source.distanceFactor = 1.0f;
    source.dopplerFactor = 1.0f;
    source.flags = (voice.flags & kXboxMuteAtMaxDistance) != 0 ? 4u : 0u;
    cxbx::audio::Calculate3D(listener, &source);
    voice.spatial.changes = 0;
    cxbx::audio::CalculateVoiceData(listener, source, {}, voice.spatial);
    if(voice.spatial.changes != 0)
    {
        ApplyBufferSettingsLocked(&buffer);
    }
}

void CommitSourceLocked(XTL::X_CDirectSoundBuffer& buffer)
{
    buffer.EmuSource = buffer.EmuPendingSource;
    buffer.EmuSourceActive = true;
    buffer.EmuSourceDirty = false;
    RefreshSourceLocked(buffer);
}

void CommitListenerLocked(bool commitSources)
{
    const bool moved = g_Listener != g_PendingListener;
    g_Listener = g_PendingListener;
    // The routing lock excludes registration and final release. Applying
    // settings resolves routed voices, which takes the list lock itself.
    for(auto* buffer = g_DSoundBuffers; buffer; buffer = buffer->EmuRegistryNext)
    {
        if(commitSources && buffer->EmuSourceDirty)
        {
            CommitSourceLocked(*buffer);
        }
        else if(moved)
        {
            RefreshSourceLocked(*buffer);
        }
    }
}

template <typename T>
HRESULT SetSourceParameter(XTL::X_CDirectSoundBuffer* object, T XTL::X_DSBuffer3D::* field, T value, DWORD apply)
{
    const HostAudioScope hostScope;
    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    auto* buffer = ResolveBuffer(object);
    if(!buffer)
    {
        return DSERR_INVALIDPARAM;
    }
    if((buffer->EmuMixBins.flags & cxbx::audio::VoiceCtrl3D) != 0)
    {
        buffer->EmuPendingSource.*field = value;
        buffer->EmuSourceDirty = true;
        if(apply == DS3D_IMMEDIATE)
        {
            CommitSourceLocked(*buffer);
        }
    }
    return DS_OK;
}
} // namespace

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetPosition(X_CDirectSoundBuffer* buffer, FLOAT x, FLOAT y, FLOAT z, DWORD apply)
{
    return SetSourceParameter(buffer, &X_DSBuffer3D::position, cxbx::audio::Vector3{ x, y, z }, apply);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMinDistance(X_CDirectSoundBuffer* buffer, FLOAT distance, DWORD apply)
{
    return SetSourceParameter(buffer, &X_DSBuffer3D::minimum, distance, apply);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMaxDistance(X_CDirectSoundBuffer* buffer, FLOAT distance, DWORD apply)
{
    return SetSourceParameter(buffer, &X_DSBuffer3D::maximum, distance, apply);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetRolloffFactor(X_CDirectSoundBuffer* buffer, FLOAT factor, DWORD apply)
{
    return SetSourceParameter(buffer, &X_DSBuffer3D::rolloff, factor, apply);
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
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetOrientation\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   xFront                    : %f\n"
               "   yFront                    : %f\n"
               "   zFront                    : %f\n"
               "   xTop                      : %f\n"
               "   yTop                      : %f\n"
               "   zTop                      : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, xFront, yFront, zFront, xTop, yTop, zTop, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.front = { xFront, yFront, zFront };
    g_PendingListener.up = { xTop, yTop, zTop };
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetDistanceFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetDistanceFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDistanceFactor,
    DWORD dwApply)
{
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetDistanceFactor\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   fDistanceFactor           : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fDistanceFactor, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.distanceFactor = fDistanceFactor;
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetRolloffFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetRolloffFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fRolloffFactor,
    DWORD dwApply)
{
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetRolloffFactor\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   fRolloffFactor            : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fRolloffFactor, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.rolloff = fRolloffFactor;
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetDopplerFactor
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetDopplerFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDopplerFactor,
    DWORD dwApply)
{
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetDopplerFactor\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   fDopplerFactor            : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, fDopplerFactor, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.dopplerFactor = fDopplerFactor;
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
    return DS_OK;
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
               "   pdsbd                     : 0x%p\n"
               "   ppBuffer                  : 0x%p\n"
               "   pUnkOuter                 : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pdsbd, ppBuffer, pUnkOuter);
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
               "   pdssd                     : 0x%p\n"
               "   ppStream                  : 0x%p\n"
               "   pUnkOuter                 : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pdssd, ppStream, pUnkOuter);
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
               "   pThis                     : 0x%p\n"
               "   pDummy                    : 0x%p\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pDummy, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   dwMixBinMask              : 0x%.8lX\n"
               "   dwHeadroom                : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwMixBinMask, dwHeadroom);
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
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetPosition\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.position = { x, y, z };
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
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
    const HostAudioScope hostScope;
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetVelocity\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener.velocity = { x, y, z };
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
    return DS_OK;
}

// ******************************************************************
// * func: EmuIDirectSound8_SetAllParameters
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSound8_SetAllParameters(
    LPDIRECTSOUND8 pThis,
    LPCDS3DLISTENER parameters,
    DWORD dwApply)
{
    const HostAudioScope hostScope;
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSound8_SetAllParameters\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   parameters                : 0x%p\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, parameters, dwApply);
    }
#endif

    // The guest listener has four float3 vectors followed by three factors.
    DS3DLISTENER data{};
    static_assert(sizeof(data) == 64 && offsetof(DS3DLISTENER, flDistanceFactor) == 52);
    if(!parameters || !EmuReadMemory(parameters, &data, sizeof(data)) || data.dwSize != sizeof(data))
    {
        return DSERR_INVALIDPARAM;
    }
    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    g_PendingListener = {
        { data.vPosition.x, data.vPosition.y, data.vPosition.z },
        { data.vVelocity.x, data.vVelocity.y, data.vVelocity.z },
        { data.vOrientFront.x, data.vOrientFront.y, data.vOrientFront.z },
        { data.vOrientTop.x, data.vOrientTop.y, data.vOrientTop.z },
        data.flDistanceFactor,
        data.flRolloffFactor,
        data.flDopplerFactor
    };
    if(dwApply == DS3D_IMMEDIATE)
    {
        CommitListenerLocked(false);
    }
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetBufferData\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pvBufferData              : 0x%p\n"
               "   dwBufferBytes             : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pvBufferData, dwBufferBytes);
    }
#endif

    if(ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

    if(dwBufferBytes == 0)
    {
        pThis->EmuGuestAdpcmBank = nullptr;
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
    const bool guestLocks = cxbx::runtime::Current().profile.guestAdpcmLocks;
    const void* hostData = pvBufferData;
    DWORD hostDataBytes = dwBufferBytes;
    std::unique_ptr<std::uint8_t[]> decodedData;
    std::unique_ptr<std::uint8_t[]> encodedData;

    if(guestFormat != NULL && guestFormat->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm)
    {
        const std::size_t decodedBytes = cxbx::audio::XboxAdpcmDecodedBytes(
            dwBufferBytes, guestFormat->nChannels);
        if(!ConfigureAdpcmHostFormat(guestFormat, hostFormat) || decodedBytes == 0 ||
           decodedBytes > MAXDWORD || pvBufferData == NULL ||
           !EmuIsReadableMemoryRange(pvBufferData, dwBufferBytes))
        {
            return DSERR_BADFORMAT;
        }

        if(!cxbx::dsound::StaticAdpcmBuffers::Allocate(
               dwBufferBytes, guestFormat->nChannels, encodedData,
               decodedData))
        {
            return E_OUTOFMEMORY;
        }

        std::memcpy(encodedData.get(), pvBufferData, dwBufferBytes);
        if(!cxbx::audio::DecodeXboxAdpcm(
               encodedData.get(), dwBufferBytes,
               guestFormat->nChannels, decodedData.get(), decodedBytes,
               guestLocks ? cxbx::audio::InvalidAdpcmBlock::Silence : cxbx::audio::InvalidAdpcmBlock::Reject))
        {
            return DSERR_BADFORMAT;
        }

        replacementFormat = &hostFormat;
        hostData = decodedData.get();
        hostDataBytes = static_cast<DWORD>(decodedBytes);
    }

    if(!hostData || !EmuIsReadableMemoryRange(hostData, hostDataBytes))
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
            // Reusing storage for a new bank must behave like a fresh voice.
            result = SetSoftwareLoopRegion(pThis->EmuDirectSoundBuffer8, 0, 0);
            cxbx::dsound::ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins, pThis->EmuMixBins.channels);
        }
    }
    if(FAILED(result))
    {
        return result;
    }

    if(guestFormat && guestFormat->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm)
    {
        g_StaticAdpcm.Install(pThis, dwBufferBytes, std::move(encodedData), std::move(decodedData), false);
        // Van Helsing recovers the allocation with Lock(ENTIREBUFFER)
        // and frees it through its own allocator after releasing the voice.
        if(guestLocks)
            pThis->EmuGuestAdpcmBank = static_cast<BYTE*>(pvBufferData);
    }
    else
    {
        g_StaticAdpcm.Release(pThis);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

    if(ResolveBuffer(pThis) == NULL || pThis->EmuDirectSoundBuffer8 == NULL ||
       dwNotifyCount > kDsoundNotificationLimit ||
       (dwNotifyCount != 0 &&
        (paNotifies == NULL ||
         !EmuIsReadableMemoryRange(paNotifies, dwNotifyCount * sizeof(*paNotifies)))))
    {
        return DSERR_INVALIDPARAM;
    }

    return cxbx::dsound::ReplaceNotifications(*pThis, dwNotifyCount, paNotifies);
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetOutputBuffer
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetOutputBuffer(
    X_CDirectSoundBuffer* pThis,
    X_CDirectSoundBuffer* pOutputBuffer)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetOutputBuffer\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pOutputBuffer             : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pOutputBuffer);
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
            cxbx::dsound::ApplyVoiceState(buffer->EmuDirectSoundBuffer8, buffer->EmuMixBins,
                                          buffer->EmuMixBins.channels);
            hRet = DS_OK;
        }
    }

    return hRet;
}

// The calculator returns a complete frame. Keep it separate from SetVolume,
// SetPitch and SetMixBins so reapplying a frame cannot compound the effect.
static HRESULT UpdateBufferSpatial(XTL::X_CDirectSoundBuffer* object,
                                   const void* frame, bool enabled)
{
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    auto* buffer = ResolveBuffer(object);
    if(buffer == nullptr)
    {
        return DSERR_INVALIDPARAM;
    }
    auto& voice = buffer->EmuMixBins;
    if(frame != nullptr)
    {
        if(!EmuIsReadableMemoryRange(frame, sizeof(voice.spatial)))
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    auto* stream = ResolveStream(object);
    if(stream == nullptr || stream->EmuState == nullptr ||
       (frame != nullptr && !EmuIsReadableMemoryRange(frame, sizeof(stream->EmuMixBins.spatial))))
    {
        return DSERR_INVALIDPARAM;
    }
    auto* state = stream->EmuState;
    const std::lock_guard streamLock(state->Lock);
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
    cxbx::dsound::ApplyVoiceState(state->HostBuffer, voice, state->HostFormat.nChannels);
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
    cxbx::audio::Listener3D listener{};
    cxbx::audio::Source3D source{};
    if(!EmuIsWritableMemoryRange(pListener, sizeof(listener)) ||
       (pBuffer != nullptr && !EmuIsWritableMemoryRange(pBuffer, sizeof(source))))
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
    cxbx::audio::Listener3D listener{};
    cxbx::audio::Source3D source{};
    cxbx::audio::VoiceData3D result{};
    if(!EmuIsReadableMemoryRange(pListener, sizeof(listener)) || !EmuIsReadableMemoryRange(pBuffer, sizeof(source)) ||
       !EmuIsWritableMemoryRange(pVoiceData, sizeof(result)))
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
       EmuIsReadableMemoryRange(points, source.curveCount * sizeof(float)))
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
    Levels levels{};
    if(pI3DL2Listener != nullptr && pI3DL2Buffer != nullptr &&
       EmuIsReadableMemoryRange(pI3DL2Buffer, sizeof(levels)))
    {
        std::memcpy(&levels, pI3DL2Buffer, sizeof(levels));
        const LONG direct = source.mode == 2 ? 0 : levels.direct;
        const LONG room = source.mode == 2 ? 0 : levels.room;
        if(result.direct != direct || result.room != room)
        {
            result.direct = direct;
            result.room = room;
            result.changes |= 0x10u;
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

    cxbx::dsound::ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins,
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
    const std::lock_guard streamLock(state->Lock);
    cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
}

// A mix-in buffer's settings are heard from the voices routed into it: they
// play by its mixbins, volumes and pitch. One level, the voice of a mix-in
// buffer is no mix-in buffer itself. Caller holds the routing lock.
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = cxbx::dsound::SetVoicePitch(&pThis->EmuMixBins, lPitch);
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
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            X_DSoundStreamState* state = stream->EmuState;
            const std::lock_guard streamLock(state->Lock);
            hRet = cxbx::dsound::SetVoicePitch(&stream->EmuMixBins, lPitch);
            cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

    HRESULT hRet = DS_OK;
    if(ResolveBuffer(pThis) == NULL || !EmuIsWritableMemoryRange(pVoiceProperties, sizeof(*pVoiceProperties)))
    {
        hRet = DSERR_INVALIDPARAM;
    }
    else
    {
        cxbx::dsound::ReadVoiceProperties(pThis->EmuMixBins, pVoiceProperties);
    }

    return hRet;
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_GetVoiceProperties(
    X_CDirectSoundStream* pThis,
    X_DSVOICEPROPS* pVoiceProperties)
{
    EmuSwapFS(); // Win2k/XP FS

    HRESULT hRet = DS_OK;
    if(pThis == NULL || !EmuIsWritableMemoryRange(pVoiceProperties, sizeof(*pVoiceProperties)))
    {
        hRet = DSERR_INVALIDPARAM;
    }
    else
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream == NULL || stream->EmuState == NULL)
        {
            hRet = DSERR_INVALIDPARAM;
        }
        else
        {
            cxbx::dsound::ReadVoiceProperties(stream->EmuMixBins, pVoiceProperties);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetFormat\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pWaveFormat               : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pWaveFormat);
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
        pWaveFormat->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm &&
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
        g_StaticAdpcm.Release(pThis);
    }

    // On Xbox the call also resets the mix-bin assignment and the pitch for
    // the new format.
    {
        cxbx::dsound::ResetMixBinsForFormat(&pThis->EmuMixBins, pWaveFormat);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetPlayRegion\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwPlayStart               : 0x%.8lX\n"
               "   dwPlayLength              : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwPlayStart, dwPlayLength);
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
        if(format->wFormatTag != WAVE_FORMAT_PCM || !EmuIsReadableMemoryRange(pThis->EmuPcmBank + dwPlayStart, length))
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
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetLoopRegion\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwLoopStart               : 0x%.8lX\n"
               "   dwLoopLength              : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwLoopStart, dwLoopLength);
    }
#endif

    if(!pThis || !ResolveBuffer(pThis) || !pThis->EmuDirectSoundBuffer8)
    {
        return DSERR_INVALIDPARAM;
    }
    // The host buffer already represents the play region. Convert encoded
    // block boundaries without wrapping a full-length loop back to zero.
    if(IsStaticXboxAdpcmBuffer(pThis))
    {
        const auto* format = GetStaticBufferFormat(pThis);
        const auto bytes = pThis->EmuXboxAdpcmPlayBytes;
        if(!format || !format->nBlockAlign || dwLoopStart >= bytes || dwLoopLength > bytes - dwLoopStart ||
           dwLoopStart % format->nBlockAlign || dwLoopLength % format->nBlockAlign)
        {
            return DSERR_INVALIDPARAM;
        }
        dwLoopStart = cxbx::audio::XboxAdpcmGuestToPcmBytes(dwLoopStart, format->nChannels);
        dwLoopLength = cxbx::audio::XboxAdpcmGuestToPcmBytes(dwLoopLength, format->nChannels);
    }
    return SetSoftwareLoopRegion(pThis->EmuDirectSoundBuffer8, dwLoopStart, dwLoopLength);
}

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetVolume
// ******************************************************************
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetVolume(
    X_CDirectSoundBuffer* pThis,
    LONG lVolume)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetVolume\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   lVolume                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, lVolume);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetHeadroom\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwHeadroom                : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwHeadroom);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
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
               "   pThis                     : 0x%p\n"
               "   dwNewPosition             : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwNewPosition);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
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
               "   pThis                     : 0x%p\n"
               "   pdwCurrentPlayCursor      : 0x%p\n"
               "   pdwCurrentWriteCursor     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pdwCurrentPlayCursor, pdwCurrentWriteCursor);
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

// Preserve the guest voice descriptors. The host mixer does not yet
// apply the MCPX envelope or filter to the samples.
template <typename Voice>
static HRESULT StoreEnvelope(Voice* voice, const void* descriptor)
{
    DWORD envelope[10]{};
    if(!voice ||
       !EmuReadMemory(descriptor, envelope, sizeof(envelope)) ||
       envelope[0] > 1 || envelope[1] > 3)
    {
        return DSERR_INVALIDPARAM;
    }
    memcpy(voice->EmuEnvelope[envelope[0]], envelope, sizeof(envelope));
    return DS_OK;
}

template <typename Voice>
static HRESULT StoreFilter(Voice* voice, const void* descriptor)
{
    DWORD filter[6]{};
    if(!voice ||
       !EmuReadMemory(descriptor, filter, sizeof(filter)) ||
       filter[0] > 3)
    {
        return DSERR_INVALIDPARAM;
    }
    memcpy(voice->EmuFilter, filter, sizeof(filter));
    return DS_OK;
}

template <typename Voice>
static HRESULT StoreLfo(Voice* voice, const void* descriptor)
{
    DWORD lfo[6]{};
    if(!voice || !EmuReadMemory(descriptor, lfo, sizeof(lfo)) || lfo[0] > 1)
    {
        return DSERR_INVALIDPARAM;
    }
    memcpy(voice->EmuLfo[lfo[0]], lfo, sizeof(lfo));
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetEG(X_CDirectSoundBuffer* buffer, const void* descriptor)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    return StoreEnvelope(ResolveBuffer(buffer), descriptor);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetLFO(X_CDirectSoundBuffer* buffer, const void* descriptor)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    return StoreLfo(ResolveBuffer(buffer), descriptor);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetFilter(X_CDirectSoundBuffer* buffer, const void* descriptor)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    return StoreFilter(ResolveBuffer(buffer), descriptor);
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_SetEG(X_CDirectSoundStream* stream, LPVOID descriptor)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    return StoreEnvelope(ResolveStream(stream), descriptor);
}

HRESULT WINAPI XTL::EmuIDirectSoundStream_SetFilter(X_CDirectSoundStream* stream, const void* descriptor)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    return StoreFilter(ResolveStream(stream), descriptor);
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_Pause(X_CDirectSoundBuffer* buffer, DWORD mode)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(!ResolveBuffer(buffer) || mode > 2)
    {
        return DSERR_INVALIDPARAM;
    }
    if(mode == 0)
    {
        return cxbx::dsound::ResumeBuffer(*buffer);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Play\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwReserved1               : 0x%.8lX\n"
               "   dwReserved2               : 0x%.8lX\n"
               "   dwFlags                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwReserved1, dwReserved2, dwFlags);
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
        // XDK 4627 ActivateVoice commits the source before the first sample.
        // Waiting for the next device commit gives distant effects a loud
        // attack. A repeat Play on an active voice leaves deferred edits alone.
        if(pThis->EmuSourceDirty)
        {
            DWORD status = 0;
            if(SUCCEEDED(pThis->EmuDirectSoundBuffer8->GetStatus(&status)) &&
               (status & DWORD{ DSBSTATUS_PLAYING }) == 0)
            {
                CommitSourceLocked(*pThis);
            }
        }
        // The volume, pan and frequency of the voice as it stands now: the
        // host buffer may be a replacement created since they were set.
        cxbx::dsound::ApplyVoiceState(pThis->EmuDirectSoundBuffer8, pThis->EmuMixBins,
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

extern "C" HRESULT WINAPI EmuMcpxApu_SetMixBinHeadroomTarget(
    XTL::LPDIRECTSOUND8 pThis, DWORD dwMixBinMask, DWORD dwHeadroom)
{
    return XTL::EmuIDirectSound8_SetMixBinHeadroom(pThis, dwMixBinMask, dwHeadroom);
}

// ?SetMixBinHeadroom@CMcpxAPU@DirectSound@@QAEJK@Z -- thiscall, one stack argument.
extern "C" __declspec(naked) VOID WINAPI EmuMcpxApu_SetMixBinHeadroom()
{
    __asm
    {
        push dword ptr [esp + 4]
        push 0
        push ecx
        call EmuMcpxApu_SetMixBinHeadroomTarget
        ret 4
    }
}

extern "C" HRESULT WINAPI EmuMcpxApu_SynchPlaybackTarget(XTL::LPDIRECTSOUND8 pThis)
{
    return XTL::EmuIDirectSound8_SynchPlayback(pThis);
}

// ?SynchPlayback@CMcpxAPU@DirectSound@@QAEJXZ -- thiscall, no arguments.
extern "C" __declspec(naked) VOID WINAPI EmuMcpxApu_SynchPlayback()
{
    __asm
    {
        push ecx
        call EmuMcpxApu_SynchPlaybackTarget
        ret
    }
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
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
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_StopEx\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   rtTimeStamp               : 0x%.016I64X\n"
               "   dwFlags                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, rtTimeStamp, dwFlags);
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
    printf("EmuDSound (0x%X): EmuDirectSoundUseFullHRTF();\n", cxbx::trace::HostThreadId());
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
               "   pszImageName              : 0x%p\n"
               "   pImageLoc                 : 0x%p\n"
               "   dwFlags                   : 0x%.8lX\n"
               "   ppImageDesc               : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pszImageName, pImageLoc, dwFlags, ppImageDesc);
    }
#endif

    if(pszImageName == nullptr || !EmuIsReadableMemoryRange(pszImageName, 1))
    {
        EmuSwapFS(); // XBox FS
        return DSERR_INVALIDPARAM;
    }

    HRESULT result = DSERR_INVALIDPARAM;
    if(dwFlags == 0)
    {
        cxbx::platform::ReadOnlyFileView view;
        if(OpenDspEffectImageFile(pszImageName, view))
        {
            result = DownloadDspEffectImage(view.Data(), view.Size(), ppImageDesc);
        }
    }
    else if(dwFlags == 1)
    {
        result = DownloadDspEffectImageSection(pszImageName, ppImageDesc);
    }

    EmuSwapFS(); // XBox FS

    return result;
}

// ******************************************************************
// * func: EmuDirectSoundDoWork
// ******************************************************************
VOID WINAPI XTL::EmuDirectSoundDoWork()
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuDSound (0x%X): EmuDirectSoundDoWork();\n", cxbx::trace::HostThreadId());
#endif

    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        g_StaticAdpcm.CommitAll(CommitStaticXboxAdpcmBuffer);
    }

    X_DSoundStreamState* state = g_DSoundStreams.PinNext();
    while(state != NULL)
    {
        X_DSoundStreamState* next = g_DSoundStreams.PinNext(state);
        X_CDirectSoundStream* owner = state->Owner;
        cxbx::dsound::PumpStream(state);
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
    printf("EmuDSound (0x%X): EmuCDirectSoundStream_Flush(0x%p);\n", cxbx::trace::HostThreadId(), pThis);
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    g_DSoundStreams.AddRef(stream);
    cxbx::dsound::FlushStream(stream->EmuState, true);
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
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_FlushEx(0x%p, 0x%.8lX);\n", cxbx::trace::HostThreadId(), pThis, dwFlags);
#endif

    X_CDirectSoundStream* stream = ResolveStream(pThis);
    if(stream == NULL || stream->EmuState == NULL)
    {
        EmuSwapFS(); // XBox FS
        return E_INVALIDARG;
    }

    g_DSoundStreams.AddRef(stream);
    cxbx::dsound::FlushStream(stream->EmuState, true);
    ReleaseStreamReference(stream);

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
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetMixBins(0x%p, 0x%p);\n", cxbx::trace::HostThreadId(), pThis, pMixBins);
#endif

    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            const std::lock_guard streamLock(state->Lock);
            hRet = cxbx::dsound::AssignMixBins(&stream->EmuMixBins, pMixBins);
            if(SUCCEEDED(hRet))
            {
                cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins,
                                              state->HostFormat.nChannels);
            }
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
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            const std::lock_guard streamLock(state->Lock);
            hRet = cxbx::dsound::SetMixBinVolumes(&stream->EmuMixBins, pMixBins);
            if(SUCCEEDED(hRet))
            {
                cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins,
                                              state->HostFormat.nChannels);
            }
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
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetOutputBuffer(0x%p, 0x%p);\n", cxbx::trace::HostThreadId(), pThis, pOutputBuffer);
#endif

    // The stream now plays into the mix-in buffer: through its mixbins, at
    // its volumes and at its pitch. A null destination has it play to its
    // own mixbins again, which keep what was set after it was routed.
    HRESULT hRet = DSERR_INVALIDPARAM;
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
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
    printf("EmuDSound (0x%X): EmuIDirectSoundStream_SetFormat(0x%p, 0x%p);\n", cxbx::trace::HostThreadId(), pThis, pWaveFormat);
#endif

    HRESULT hRet = DSERR_INVALIDPARAM;
    if(pWaveFormat != NULL && EmuIsReadableMemoryRange(pWaveFormat, sizeof(WAVEFORMATEX)))
    {
        const std::lock_guard lock(g_DSoundVoiceRoutingLock);
        XTL::X_CDirectSoundStream* stream = ResolveStream(pThis);
        if(stream != NULL && stream->EmuState != NULL)
        {
            XTL::X_DSoundStreamState* state = stream->EmuState;
            const std::lock_guard streamLock(state->Lock);
            hRet = ConfigureStreamBuffer(state, pWaveFormat);
            if(SUCCEEDED(hRet))
            {
                hRet = cxbx::dsound::ResetMixBinsForFormat(&stream->EmuMixBins, pWaveFormat);
                stream->EmuMixBins.pitch =
                    cxbx::audio::CalculatePitch(state->Format.nSamplesPerSec);
                cxbx::dsound::ApplyVoiceState(state->HostBuffer, stream->EmuMixBins, state->HostFormat.nChannels);
            }
        }
    }

    EmuSwapFS(); // XBox FS

    return hRet;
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Lock\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwOffset                  : 0x%.8lX\n"
               "   dwBytes                   : 0x%.8lX\n"
               "   dwFlags                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwOffset, dwBytes, dwFlags);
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

        BYTE* bank = pThis->EmuXboxAdpcmBuffer;
        if(pThis->EmuGuestAdpcmBank)
        {
            bank = pThis->EmuGuestAdpcmBank;
            if(!EmuIsWritableMemoryRange(bank, pThis->EmuGuestBufferBytes))
                return DSERR_INVALIDPARAM;
        }
        *ppvAudioPtr1 = bank + dwOffset;
        *pdwAudioBytes1 = firstBytes;
        if(ppvAudioPtr2 != NULL)
        {
            *ppvAudioPtr2 =
                secondBytes != 0 ? bank : NULL;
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
        static cxbx::kernel::StablePageBuffers scratch;
        auto* pMem = scratch.Acquire(pThis, dwBytes);
        if(ppvAudioPtr1)
        {
            *ppvAudioPtr1 = pMem;
        }
        if(pdwAudioBytes1)
        {
            *pdwAudioBytes1 = pMem ? dwBytes : 0;
        }
        if(ppvAudioPtr2)
        {
            *ppvAudioPtr2 = nullptr;
        }
        if(pdwAudioBytes2)
        {
            *pdwAudioBytes2 = 0;
        }
        return pMem ? DS_OK : DSERR_OUTOFMEMORY;
    }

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

    if(FAILED(hRet))
    {
        EmuWarning("Buffer Lock FAILED");
    }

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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Unlock\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pvLock1                   : 0x%p\n"
               "   dwLockSize1               : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pvLock1, dwLockSize1);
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
HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMixBins3936(X_CDirectSoundBuffer* buffer, DWORD mask)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(!ResolveBuffer(buffer))
    {
        return DSERR_INVALIDPARAM;
    }
    cxbx::audio::SetMixBinMask(buffer->EmuMixBins, mask);
    ApplyBufferSettingsLocked(buffer);
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMixBinVolumes3936(X_CDirectSoundBuffer* buffer, DWORD mask, const LONG* volumes)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    std::int32_t packed[cxbx::audio::kMixBinCount]{};
    const auto count = static_cast<std::size_t>(std::popcount(mask));
    if(!ResolveBuffer(buffer) || (volumes && count && !EmuReadMemory(volumes, packed, count * sizeof(*packed))))
    {
        return DSERR_INVALIDPARAM;
    }
    cxbx::audio::SetMaskedVolumes(buffer->EmuMixBins, mask, std::span(packed).first(count));
    ApplyBufferSettingsLocked(buffer);
    return DS_OK;
}

HRESULT WINAPI XTL::EmuIDirectSoundBuffer8_SetMixBins(
    X_CDirectSoundBuffer* pThis,
    const X_DSMIXBINS* pMixBins)
{
    const HostAudioScope hostScope;
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetMixBins\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pMixBins                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pMixBins);
    }
#endif

    // The assignment is recorded for GetVoiceProperties and decides where
    // the voice is heard: its mixbins' speakers, nowhere for none.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = cxbx::dsound::AssignMixBins(&pThis->EmuMixBins, pMixBins);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);
    if(pThis != NULL && ResolveBuffer(pThis) == NULL)
    {
        return DSERR_INVALIDPARAM;
    }

#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_GetStatus\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pdwStatus                 : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pdwStatus);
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
    const HostAudioScope hostScope;

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuCDirectSound_CommitDeferredSettings\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
    }
#endif

    const std::lock_guard lock(g_DSoundVoiceRoutingLock);
    CommitListenerLocked(true);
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
               "   pThis                     : 0x%p\n"
               "   pDSCaps                   : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pDSCaps);
    }
#endif

    // Xbox DSCAPS reports hardware voice/memory headroom. The host mixes in
    // software, so report generous free resources and no memory pressure.
    if(pDSCaps != NULL && EmuIsWritableMemoryRange(pDSCaps, 16))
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_Release\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis);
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
            uRet = pThis->EmuDirectSoundBuffer8->Release();

            if(uRet == 0)
            {
                pThis->EmuDirectSoundBuffer8 = NULL;
                g_StaticAdpcm.Release(pThis);
            }
        }
        else
        {
            g_StaticAdpcm.Release(pThis);
        }

        if(uRet == 0)
        {
            XTL::X_CDirectSoundBuffer* pOutput = OutputBufferOf(pThis->EmuMixBins.output);
            if(pOutput != NULL)
            {
                cxbx::dsound::DisconnectVoice(&pThis->EmuRoute, pOutput);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetMixBinVolumes\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   pMixBins                  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pMixBins);
    }
#endif

    // The volumes are recorded for GetVoiceProperties and attenuate the
    // voice on their mixbins.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        hRet = cxbx::dsound::SetMixBinVolumes(&pThis->EmuMixBins, pMixBins);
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
    const std::lock_guard routingLock(g_DSoundVoiceRoutingLock);

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuDSound (0x%X): EmuIDirectSoundBuffer8_SetFrequency\n"
               "(\n"
               "   pThis                     : 0x%p\n"
               "   dwFrequency               : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwFrequency);
    }
#endif

    // "Internally, SetFrequency calls SetPitch": the pitch of the rate given,
    // or of the buffer's format for 0.
    HRESULT hRet = DSERR_INVALIDPARAM;
    if(ResolveBuffer(pThis) != NULL)
    {
        const WAVEFORMATEX* pFormat = GetStaticBufferFormat(pThis);
        hRet = cxbx::dsound::SetVoicePitch(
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
               "   pThis                     : 0x%p\n"
               "   dwInsideConeAngle         : 0x%.8lX\n"
               "   dwOutsideConeAngle        : 0x%.8lX\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwInsideConeAngle, dwOutsideConeAngle, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   pds3db                    : 0x%p\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, pds3db, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   x                         : %f\n"
               "   y                         : %f\n"
               "   z                         : %f\n"
               "   dwApply                   : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, x, y, z, dwApply);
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
               "   pThis                     : 0x%p\n"
               "   dwArg1                    : 0x%.8lX\n"
               "   dwArg2                    : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), pThis, dwArg1, dwArg2);
    }
#endif

    EmuSwapFS(); // XBox FS

    return DS_OK;
}
