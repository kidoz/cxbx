// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_STATIC_ADPCM_H
#define CXBX_STATIC_ADPCM_H

#include "dsound_buffer.h"
#include "guest_memory_range.h"
#include "core/xbox_adpcm_decoder.h"
#include "core/dsound_voice_model.h"
#include <cstring>
#include <shared_mutex>
#include <mutex>
#include <memory>
#include <new>

namespace cxbx::dsound
{
constexpr DWORD kStaticBufferWaveFormatCapacity = 64;

inline bool CacheStaticBufferFormat(XTL::X_CDirectSoundBuffer* buffer,
                                    const WAVEFORMATEX* format)
{
    if(buffer == NULL || format == NULL ||
       !EmuIsReadableMemoryRange(format, sizeof(WAVEFORMATEX)))
    {
        return false;
    }

    const DWORD formatBytes = sizeof(WAVEFORMATEX) + format->cbSize;
    if(formatBytes > kStaticBufferWaveFormatCapacity ||
       !EmuIsReadableMemoryRange(format, formatBytes))
    {
        return false;
    }

    std::memcpy(buffer->EmuWaveFormat, format, formatBytes);
    buffer->EmuWaveFormatBytes = formatBytes;
    return true;
}

inline bool ConfigureAdpcmHostFormat(const WAVEFORMATEX* guestFormat,
                                     WAVEFORMATEX& hostFormat)
{
    if(guestFormat == NULL || guestFormat->wFormatTag != cxbx::dsound::kWaveFormatXboxAdpcm)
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

inline const WAVEFORMATEX* GetStaticBufferFormat(
    const XTL::X_CDirectSoundBuffer* buffer)
{
    if(buffer == NULL ||
       buffer->EmuWaveFormatBytes < sizeof(WAVEFORMATEX))
    {
        return NULL;
    }
    return reinterpret_cast<const WAVEFORMATEX*>(buffer->EmuWaveFormat);
}

inline bool IsStaticXboxAdpcmBuffer(const XTL::X_CDirectSoundBuffer* buffer)
{
    const WAVEFORMATEX* format = GetStaticBufferFormat(buffer);
    return format != NULL && format->wFormatTag == cxbx::dsound::kWaveFormatXboxAdpcm;
}

// Unregister before freeing sample storage. A shared lock pins the
// intrusive list during the audio pump.
class StaticAdpcmBuffers
{
    std::shared_mutex mutex;
    XTL::X_CDirectSoundBuffer* head = nullptr;

    void Register(XTL::X_CDirectSoundBuffer* buffer)
    {
        if(buffer == nullptr)
        {
            return;
        }

        const std::lock_guard listLock(mutex);
        if(!buffer->EmuXboxAdpcmRegistered)
        {
            buffer->EmuXboxAdpcmNext = head;
            head = buffer;
            buffer->EmuXboxAdpcmRegistered = true;
        }
    }

    void Unregister(XTL::X_CDirectSoundBuffer* buffer)
    {
        if(buffer == nullptr)
        {
            return;
        }

        const std::lock_guard listLock(mutex);
        if(!buffer->EmuXboxAdpcmRegistered)
        {
            return;
        }
        XTL::X_CDirectSoundBuffer** link = &head;
        while(*link != nullptr && *link != buffer)
        {
            link = &(*link)->EmuXboxAdpcmNext;
        }
        if(*link == buffer)
        {
            *link = buffer->EmuXboxAdpcmNext;
        }
        buffer->EmuXboxAdpcmNext = nullptr;
        buffer->EmuXboxAdpcmRegistered = false;
    }

  public:
    void Release(XTL::X_CDirectSoundBuffer* buffer)
    {
        if(buffer == nullptr)
        {
            return;
        }

        Unregister(buffer);
        delete[] buffer->EmuXboxAdpcmBuffer;
        delete[] buffer->EmuXboxAdpcmDecodedBuffer;
        buffer->EmuGuestAdpcmBank = nullptr;
        buffer->EmuXboxAdpcmBuffer = nullptr;
        buffer->EmuXboxAdpcmDecodedBuffer = nullptr;
        buffer->EmuGuestBufferBytes = 0;
        buffer->EmuXboxAdpcmPlayStart = 0;
        buffer->EmuXboxAdpcmPlayBytes = 0;
        buffer->EmuXboxAdpcmDirty = false;
    }

    static bool Allocate(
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
        return encodedBuffer != nullptr && decodedBuffer != nullptr;
    }

    void Install(
        XTL::X_CDirectSoundBuffer* buffer, DWORD guestBytes,
        std::unique_ptr<std::uint8_t[]> encodedBuffer,
        std::unique_ptr<std::uint8_t[]> decodedBuffer, bool dirty)
    {
        Release(buffer);
        buffer->EmuGuestBufferBytes = guestBytes;
        buffer->EmuXboxAdpcmPlayBytes = guestBytes;
        buffer->EmuXboxAdpcmBuffer = encodedBuffer.release();
        buffer->EmuXboxAdpcmDecodedBuffer = decodedBuffer.release();
        buffer->EmuXboxAdpcmDirty = dirty;
        Register(buffer);
    }

    template <class Commit>
    void CommitAll(Commit commit)
    {
        const std::shared_lock listLock(mutex);
        for(auto* buffer = head; buffer; buffer = buffer->EmuXboxAdpcmNext)
        {
            commit(buffer);
        }
    }
};
} // namespace cxbx::dsound

#endif
