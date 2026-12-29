// DirectSound-compatible software buffers for mixed and silent playback.
#define _XBOXKRNL_LOCAL_

#include "emulation_runtime.h"
#include "guest_memory_range.h"
#include "core/software_audio_buffer.h"

#include <atomic>
#include <cstring>
#include <new>
#include <utility>

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "dsound_emulation.h"
#include "dsound_null_host.h"

namespace
{
using SoftwareAudioBuffer = ::cxbx::audio::SoftwareAudioBuffer;
using PlaybackClock = ::cxbx::audio::AudioClock;

// Only the DirectSound boundary handles native events. Retain a duplicate
// so closing a guest handle cannot invalidate a pending notification.
class NotificationEvent final : public ::cxbx::audio::AudioEvent
{
  public:
    ~NotificationEvent() override
    {
        if(event)
        {
            CloseHandle(event);
        }
    }

    bool Duplicate(HANDLE source)
    {
        return source && DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(),
                                         &event, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }

    void Signal() noexcept override
    {
        SetEvent(event);
    }

  private:
    HANDLE event = nullptr;
};

// The reference count of a COM object: one from the creation.
class ReferenceCounted
{
  public:
    virtual ~ReferenceCounted() = default;

    ULONG AddReference() noexcept
    {
        return references.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    ULONG ReleaseReference() noexcept
    {
        return references.fetch_sub(1, std::memory_order_acq_rel) - 1;
    }

  private:
    std::atomic<ULONG> references{ 1 };
};

// The vendored COM interfaces declare every method __declspec(nothrow) in
// C++ (STDMETHOD under MS extensions). The overrides below are plain
// virtual functions and none of them throws; the mismatch is not actionable.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmicrosoft-exception-spec"

class SoftwareBuffer final : public ReferenceCounted,
                             public IDirectSoundBuffer,
                             public IDirectSoundNotify
{
  public:
    // What IDirectSound8::CreateSoundBuffer makes of a descriptor: the
    // arguments are refused as the host refuses them, and the buffer comes
    // with one reference.
    static HRESULT Create(const DSBUFFERDESC* descriptor, IDirectSoundBuffer** buffer, PlaybackClock clock) noexcept
    {
        if(buffer == nullptr)
        {
            return E_POINTER;
        }

        *buffer = nullptr;
        const WAVEFORMATEX* format =
            descriptor != nullptr && descriptor->dwSize >= sizeof(DSBUFFERDESC)
                ? descriptor->lpwfxFormat
                : nullptr;
        if(descriptor == nullptr || descriptor->dwSize < sizeof(DSBUFFERDESC) ||
           format == nullptr || format->cbSize > 256 ||
           format->nBlockAlign == 0 || format->nAvgBytesPerSec == 0 ||
           descriptor->dwBufferBytes < format->nBlockAlign)
        {
            return DSERR_INVALIDPARAM;
        }

        const std::size_t formatSize = sizeof(WAVEFORMATEX) + format->cbSize;
        if(!EmuIsReadableMemoryRange(format, formatSize))
        {
            return DSERR_INVALIDPARAM;
        }

        std::unique_ptr<std::uint8_t[]> formatStorage(new(std::nothrow) std::uint8_t[formatSize]);
        if(formatStorage == nullptr)
        {
            return DSERR_OUTOFMEMORY;
        }
        std::memcpy(formatStorage.get(), format, formatSize);
        const WAVEFORMATEX soundFormat = *format;

        const ::cxbx::audio::PcmVoice voice{ soundFormat.nChannels, soundFormat.wBitsPerSample,
                                             soundFormat.nSamplesPerSec };
        if(clock)
        {
            // The HLE decodes Xbox ADPCM before upload. Extensible integer
            // PCM uses the same interleaved samples as WAVE_FORMAT_PCM.
            constexpr GUID pcm = { 1, 0, 0x10, { 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 } };
            const bool extended = soundFormat.wFormatTag == 0xFFFE && soundFormat.cbSize >= 22 &&
                                  std::memcmp(formatStorage.get() + 24, &pcm, sizeof(pcm)) == 0;
            if((soundFormat.wFormatTag != WAVE_FORMAT_PCM && !extended) ||
               !voice.Valid() || soundFormat.nBlockAlign != voice.channels * (voice.bits / 8) ||
               soundFormat.nAvgBytesPerSec != static_cast<std::uint64_t>(voice.frequency) * soundFormat.nBlockAlign)
            {
                return DSERR_BADFORMAT;
            }
        }

        std::unique_ptr<SoftwareAudioBuffer> audio =
            SoftwareAudioBuffer::Create(descriptor->dwBufferBytes, soundFormat.nAvgBytesPerSec,
                                    soundFormat.nBlockAlign);
        if(audio == nullptr || (clock && !audio->EnableMixing(voice, clock)))
        {
            return DSERR_OUTOFMEMORY;
        }

        SoftwareBuffer* created = new(std::nothrow)
            SoftwareBuffer(std::move(audio), std::move(formatStorage), formatSize,
                           soundFormat, descriptor->dwFlags);
        if(created == nullptr)
        {
            return DSERR_OUTOFMEMORY;
        }

        *buffer = created;
        return DS_OK;
    }

    ~SoftwareBuffer() = default;

    // IUnknown, for either interface.
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if(object == nullptr)
        {
            return E_POINTER;
        }

        void* found = nullptr;
        if(IsEqualIID(riid, IID_IDirectSoundBuffer))
        {
            found = static_cast<IDirectSoundBuffer*>(this);
        }
        else if(IsEqualIID(riid, IID_IDirectSoundNotify) &&
                (flags & DSBCAPS_CTRLPOSITIONNOTIFY) != 0)
        {
            found = static_cast<IDirectSoundNotify*>(this);
        }
        else if(IsEqualIID(riid, IID_IUnknown))
        {
            found = static_cast<IUnknown*>(static_cast<IDirectSoundBuffer*>(this));
        }

        *object = found;
        if(found == nullptr)
        {
            return E_NOINTERFACE;
        }

        AddReference();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return AddReference();
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = ReleaseReference();
        if(remaining == 0)
        {
            delete this;
        }

        return remaining;
    }

    // IDirectSoundBuffer
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS caps) override
    {
        if(caps == nullptr || caps->dwSize < sizeof(DSBCAPS))
        {
            return DSERR_INVALIDPARAM;
        }

        caps->dwFlags = flags;
        caps->dwBufferBytes = audio->Bytes();
        caps->dwUnlockTransferRate = 0;
        caps->dwPlayCpuOverhead = 0;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD playCursor, LPDWORD writeCursor) override
    {
        std::uint32_t play = 0;
        std::uint32_t write = 0;
        audio->GetPosition(play, write);
        if(playCursor != nullptr)
        {
            *playCursor = play;
        }

        if(writeCursor != nullptr)
        {
            *writeCursor = write;
        }

        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX wanted, DWORD sizeAllocated,
                                        LPDWORD sizeWritten) override
    {
        if(sizeWritten != nullptr)
        {
            *sizeWritten = formatSize;
        }

        if(wanted == nullptr)
        {
            return DS_OK;
        }

        if(sizeAllocated < formatSize)
        {
            return DSERR_INVALIDPARAM;
        }

        std::memcpy(wanted, formatStorage.get(), formatSize);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetVolume(LPLONG wanted) override
    {
        if((flags & DSBCAPS_CTRLVOLUME) == 0 || wanted == nullptr)
        {
            return DSERR_INVALIDCALL;
        }

        *wanted = volume;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPan(LPLONG wanted) override
    {
        if((flags & DSBCAPS_CTRLPAN) == 0 || wanted == nullptr)
        {
            return DSERR_INVALIDCALL;
        }

        *wanted = pan;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD wanted) override
    {
        if((flags & DSBCAPS_CTRLFREQUENCY) == 0 || wanted == nullptr)
        {
            return DSERR_INVALIDCALL;
        }

        *wanted = frequency;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD status) override
    {
        if(status == nullptr)
        {
            return DSERR_INVALIDPARAM;
        }

        *status = audio->IsPlaying() ? (looping ? DSBSTATUS_PLAYING | DSBSTATUS_LOOPING
                                                : DSBSTATUS_PLAYING)
                                     : 0;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND device,
                                         LPCDSBUFFERDESC descriptor) override
    {
        (void)device;
        (void)descriptor;
        return DSERR_ALREADYINITIALIZED;
    }

    HRESULT STDMETHODCALLTYPE Lock(DWORD offset, DWORD bytes, LPVOID* first,
                                   LPDWORD firstBytes, LPVOID* second, LPDWORD secondBytes,
                                   DWORD lockFlags) override
    {
        if(first == nullptr || firstBytes == nullptr)
        {
            return DSERR_INVALIDPARAM;
        }

        std::uint8_t* firstPart = nullptr;
        std::uint32_t firstPartBytes = 0;
        std::uint8_t* secondPart = nullptr;
        std::uint32_t secondPartBytes = 0;
        *first = nullptr;
        *firstBytes = 0;
        if(second != nullptr)
        {
            *second = nullptr;
        }

        if(secondBytes != nullptr)
        {
            *secondBytes = 0;
        }

        PublishPending();
        if(!audio->Lock(offset, bytes, lockFlags, firstPart, firstPartBytes, secondPart,
                        secondPartBytes))
        {
            return DSERR_INVALIDPARAM;
        }

        pending = { firstPart, firstPartBytes, secondPart, secondPartBytes };
        *first = firstPart;
        *firstBytes = firstPartBytes;
        if(second != nullptr)
        {
            *second = secondPart;
        }

        if(secondBytes != nullptr)
        {
            *secondBytes = secondPartBytes;
        }

        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Play(DWORD reserved1, DWORD priority, DWORD playFlags) override
    {
        (void)priority;
        if(reserved1 != 0 || (playFlags & ~DSBPLAY_LOOPING) != 0)
        {
            return DSERR_INVALIDPARAM;
        }

        looping = (playFlags & DSBPLAY_LOOPING) != 0;
        PublishPending();
        audio->Play(looping);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD newPosition) override
    {
        return audio->SetPosition(newPosition) ? DS_OK : DSERR_INVALIDPARAM;
    }

    HRESULT SetLoopRegion(DWORD start, DWORD length) noexcept
    {
        return audio->SetLoopRegion(start, length) ? DS_OK : DSERR_INVALIDPARAM;
    }

    HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX newFormat) override
    {
        // The primary buffer's alone.
        (void)newFormat;
        return DSERR_INVALIDCALL;
    }

    void SetVoice(LONG newVolume, LONG newPan, DWORD newFrequency, cxbx::audio::StereoLevels levels) noexcept
    {
        volume = newVolume;
        pan = newPan;
        frequency = newFrequency;
        audio->SetVoice(levels, frequency, format.nSamplesPerSec);
    }

    HRESULT STDMETHODCALLTYPE SetVolume(LONG newVolume) override
    {
        if((flags & DSBCAPS_CTRLVOLUME) == 0)
        {
            return DSERR_INVALIDCALL;
        }

        if(newVolume < DSBVOLUME_MIN || newVolume > DSBVOLUME_MAX)
        {
            return DSERR_INVALIDPARAM;
        }

        volume = newVolume;
        audio->SetGain(volume, pan);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetPan(LONG newPan) override
    {
        if((flags & DSBCAPS_CTRLPAN) == 0)
        {
            return DSERR_INVALIDCALL;
        }

        if(newPan < DSBPAN_LEFT || newPan > DSBPAN_RIGHT)
        {
            return DSERR_INVALIDPARAM;
        }

        pan = newPan;
        audio->SetGain(volume, pan);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFrequency(DWORD newFrequency) override
    {
        if((flags & DSBCAPS_CTRLFREQUENCY) == 0)
        {
            return DSERR_INVALIDCALL;
        }

        if(newFrequency < DSBFREQUENCY_MIN || newFrequency > DSBFREQUENCY_MAX)
        {
            return DSERR_INVALIDPARAM;
        }

        frequency = newFrequency;
        audio->SetFrequency(newFrequency, format.nSamplesPerSec);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Stop() override
    {
        looping = false;
        audio->Stop();
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Unlock(LPVOID first, DWORD firstBytes, LPVOID second,
                                     DWORD secondBytes) override
    {
        if(!audio->Commit(first, firstBytes, second, secondBytes))
        {
            return DSERR_INVALIDPARAM;
        }
        pending = {};
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Restore() override
    {
        // Nothing is ever lost.
        return DS_OK;
    }

    // IDirectSoundNotify
    HRESULT STDMETHODCALLTYPE SetNotificationPositions(
        DWORD count, LPCDSBPOSITIONNOTIFY notifications) override
    {
        if(count > ::cxbx::audio::kAudioMaxNotifications ||
           (count != 0 && notifications == nullptr))
        {
            return DSERR_INVALIDPARAM;
        }
        if(count != 0 && !EmuIsReadableMemoryRange(notifications, count * sizeof(*notifications)))
        {
            return DSERR_INVALIDPARAM;
        }

        std::unique_ptr<::cxbx::audio::AudioNotification[]> translated(
            new(std::nothrow)::cxbx::audio::AudioNotification[count]());
        if(translated == nullptr)
        {
            return DSERR_OUTOFMEMORY;
        }

        try
        {
            for(DWORD i = 0; i < count; ++i)
            {
                auto event = std::make_shared<NotificationEvent>();
                if(!event->Duplicate(notifications[i].hEventNotify))
                {
                    return DSERR_INVALIDPARAM;
                }
                translated[i] = { notifications[i].dwOffset, std::move(event) };
            }
        }
        catch(const std::bad_alloc&)
        {
            return DSERR_OUTOFMEMORY;
        }

        return audio->SetNotifications(translated.get(), count) ? DS_OK : DSERR_INVALIDPARAM;
    }

  private:
    SoftwareBuffer(std::unique_ptr<SoftwareAudioBuffer> sound,
                   std::unique_ptr<std::uint8_t[]> formatBytes, std::uint32_t bytes,
                   const WAVEFORMATEX& soundFormat, DWORD caps) noexcept
        : audio(std::move(sound)), formatStorage(std::move(formatBytes)),
          formatSize(bytes), format(soundFormat), flags(caps),
          frequency(soundFormat.nSamplesPerSec)
    {
    }

    // Some Xbox Unlock implementations are call-free no-ops. Keep one
    // pending region per buffer and publish it on the next Lock or Play.
    struct PendingLock
    {
        void* first;
        DWORD firstBytes;
        void* second;
        DWORD secondBytes;
    } pending{};

    void PublishPending() noexcept
    {
        if(pending.first)
        {
            audio->Commit(pending.first, pending.firstBytes, pending.second, pending.secondBytes);
            pending = {};
        }
    }

    std::unique_ptr<SoftwareAudioBuffer> audio;
    std::unique_ptr<std::uint8_t[]> formatStorage;
    std::uint32_t formatSize;
    WAVEFORMATEX format;
    DWORD flags;
    LONG volume = 0;
    LONG pan = 0;
    DWORD frequency;
    bool looping = false;
};

class SoftwareDevice final : public ReferenceCounted, public IDirectSound8
{
    PlaybackClock clock;

  public:
    explicit SoftwareDevice(PlaybackClock playbackClock) noexcept : clock(playbackClock) {}

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if(object == nullptr)
        {
            return E_POINTER;
        }

        IUnknown* found = nullptr;
        if(IsEqualIID(riid, IID_IDirectSound8))
        {
            found = static_cast<IDirectSound8*>(this);
        }
        else if(IsEqualIID(riid, IID_IDirectSound))
        {
            found = static_cast<IDirectSound*>(this);
        }
        else if(IsEqualIID(riid, IID_IUnknown))
        {
            found = static_cast<IUnknown*>(static_cast<IDirectSound*>(this));
        }

        *object = found;
        if(found == nullptr)
        {
            return E_NOINTERFACE;
        }

        AddReference();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return AddReference();
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG remaining = ReleaseReference();
        if(remaining == 0)
        {
            delete this;
        }

        return remaining;
    }

    // IDirectSound
    HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC descriptor,
                                                LPDIRECTSOUNDBUFFER* buffer,
                                                LPUNKNOWN outer) override
    {
        if(buffer == nullptr)
        {
            return E_POINTER;
        }

        *buffer = nullptr;
        return outer != nullptr ? DSERR_INVALIDPARAM : SoftwareBuffer::Create(descriptor, buffer, clock);
    }

    HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS caps) override
    {
        if(caps == nullptr || caps->dwSize < sizeof(DSCAPS))
        {
            return DSERR_INVALIDPARAM;
        }

        caps->dwFlags = DSCAPS_CERTIFIED;
        caps->dwMinSecondarySampleRate = DSBFREQUENCY_MIN;
        caps->dwMaxSecondarySampleRate = DSBFREQUENCY_MAX;
        caps->dwPrimaryBuffers = 1;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER original,
                                                   LPDIRECTSOUNDBUFFER* duplicate) override
    {
        (void)original;
        if(duplicate != nullptr)
        {
            *duplicate = nullptr;
        }

        return DSERR_INVALIDCALL;
    }

    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND window, DWORD level) override
    {
        // There is nobody to be cooperative with.
        (void)window;
        (void)level;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Compact() override
    {
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD config) override
    {
        if(config == nullptr)
        {
            return DSERR_INVALIDPARAM;
        }

        *config = DSSPEAKER_STEREO;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD config) override
    {
        (void)config;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPCGUID deviceId) override
    {
        (void)deviceId;
        return DSERR_ALREADYINITIALIZED;
    }

    // IDirectSound8
    HRESULT STDMETHODCALLTYPE VerifyCertification(LPDWORD certified) override
    {
        if(certified == nullptr)
        {
            return DSERR_INVALIDPARAM;
        }

        *certified = DS_CERTIFIED;
        return DS_OK;
    }
};
#pragma clang diagnostic pop
} // namespace

IDirectSound8* CreateSoftwareHostDevice(PlaybackClock clock) noexcept
{
    return new(std::nothrow) SoftwareDevice(clock);
}

IDirectSound8* CreateNullHostDevice() noexcept
{
    return CreateSoftwareHostDevice(nullptr);
}

void SetSoftwareVoice(IDirectSoundBuffer* buffer, LONG volume, LONG pan, DWORD frequency,
                      cxbx::audio::StereoLevels levels) noexcept
{
    if(auto* software = dynamic_cast<SoftwareBuffer*>(buffer))
    {
        software->SetVoice(volume, pan, frequency, levels);
    }
}

HRESULT SetSoftwareLoopRegion(IDirectSoundBuffer* buffer, DWORD start, DWORD length) noexcept
{
    auto* software = dynamic_cast<SoftwareBuffer*>(buffer);
    return software ? software->SetLoopRegion(start, length) : DSERR_INVALIDPARAM;
}
} // namespace XTL
