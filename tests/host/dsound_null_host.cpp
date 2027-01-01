// Host test for the null DirectSound COM device: interface, buffer lifecycle,
// format round-trip, lock/play state, and notification parameter validation.
#include "emulation_runtime.h"
#include "core/software_audio_buffer.h"

namespace XTL
{
#include "dsound_emulation.h"
#include "dsound_null_host.h"
} // namespace XTL

#include "static_buffer_upload.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace
{
void require(bool condition, const char* message)
{
    if(!condition)
    {
        throw std::runtime_error(message);
    }
}

struct UploadBuffer
{
    BYTE first[2]{};
    BYTE second[2]{};
    HRESULT lockResult = DS_OK;
    HRESULT unlockResult = DS_OK;
    DWORD tail = 2;
    unsigned unlocks = 0;

    HRESULT Lock(DWORD, DWORD, void** a, DWORD* aSize, void** b, DWORD* bSize, DWORD)
    {
        *a = first;
        *b = second;
        *aSize = 2;
        *bSize = tail;
        return lockResult;
    }

    HRESULT Unlock(void*, DWORD, void*, DWORD)
    {
        ++unlocks;
        return unlockResult;
    }
};

void CheckBufferUpload()
{
    using cxbx::audio::UploadPcmRegion;
    const BYTE data[] = { 1, 2, 3, 4 };
    UploadBuffer buffer;
    require(UploadPcmRegion<UploadBuffer>(nullptr, data, 4) == DSERR_INVALIDPARAM &&
                UploadPcmRegion(&buffer, nullptr, 4) == DSERR_INVALIDPARAM &&
                UploadPcmRegion(&buffer, data, 0) == DSERR_INVALIDPARAM && buffer.unlocks == 0,
            "invalid upload");
    buffer.lockResult = DSERR_BUFFERLOST;
    require(UploadPcmRegion(&buffer, data, 4) == DSERR_BUFFERLOST && buffer.unlocks == 0, "failed lock");
    buffer.lockResult = DS_OK;
    buffer.tail = 1;
    require(UploadPcmRegion(&buffer, data, 4) == DSERR_BUFFERLOST && buffer.unlocks == 1 && buffer.first[0] == 0,
            "short lock rejected before writing");
    buffer.tail = 2;
    buffer.unlockResult = DSERR_INVALIDCALL;
    require(UploadPcmRegion(&buffer, data, 4) == DSERR_INVALIDCALL && buffer.unlocks == 2, "failed unlock");
    buffer.unlockResult = DS_OK;
    require(UploadPcmRegion(&buffer, data, 4) == DS_OK && buffer.unlocks == 3 &&
                std::memcmp(buffer.first, data, 2) == 0 && std::memcmp(buffer.second, data + 2, 2) == 0,
            "split upload");
}

XTL::DSBUFFERDESC MakeDescriptor(WAVEFORMATEX* format, DWORD bytes)
{
    XTL::DSBUFFERDESC descriptor = {};
    descriptor.dwSize = sizeof(descriptor);
    descriptor.dwFlags = DSBCAPS_CTRLVOLUME | DSBCAPS_CTRLPAN | DSBCAPS_CTRLFREQUENCY |
                         DSBCAPS_CTRLPOSITIONNOTIFY;
    descriptor.dwBufferBytes = bytes;
    descriptor.lpwfxFormat = format;
    return descriptor;
}

void CheckMixedPlayback()
{
    using namespace cxbx::audio;
    static std::uint64_t ticks = 0;
    auto* device = XTL::CreateSoftwareHostDevice([] { return ticks; });
    require(device != nullptr, "software device creation");
    WAVEFORMATEX format{ WAVE_FORMAT_PCM, 1, OutputRate, OutputRate, 1, 8, 0 };
    auto descriptor = MakeDescriptor(&format, 4);
    XTL::IDirectSoundBuffer* buffer = nullptr;
    require(device->CreateSoundBuffer(&descriptor, &buffer, nullptr) == DS_OK, "software buffer");
    device->Release();

    void* first = nullptr;
    void* second = nullptr;
    DWORD head = 0;
    DWORD tail = 0;
    require(buffer->Play(0, 0, DSBPLAY_LOOPING) == DS_OK, "mixed play");
    require(buffer->Lock(2, 4, &first, &head, &second, &tail, 0) == DS_OK &&
                head == 2 && tail == 2,
            "wrapping lock");
    std::memset(first, 192, head);
    std::memset(second, 64, tail);
    MixBlock block{};
    SoftwareAudioBuffer::MixAll(block, 100000);
    require(block[0] == 0 && block[4] == 0, "locked writes are private");
    require(buffer->Unlock(first, head + 1, second, tail) == DSERR_INVALIDPARAM, "invalid unlock");
    require(buffer->Unlock(first, head, second, tail) == DS_OK, "publish wrapping lock");
    require(buffer->SetPan(10000) == DS_OK && buffer->SetFrequency(24000) == DS_OK, "mix controls");
    XTL::SetSoftwareVoice(buffer, -600, -10000, 48000, { -600, -10000 });
    LONG pan = 0;
    DWORD rate = 0;
    require(buffer->GetPan(&pan) == DS_OK && pan == -10000 &&
                buffer->GetFrequency(&rate) == DS_OK && rate == 48000,
            "combined voice controls are visible to the guest");
    XTL::SetSoftwareVoice(buffer, 0, 10000, 24000, { -10000, 0 });
    require(buffer->SetCurrentPosition(2) == DS_OK, "seek before next block");
    SoftwareAudioBuffer::MixAll(block, 200000);
    require(block[0] == 0 && block[1] == 0.5f && block[9] == -0.5f, "seek and pitch");
    DWORD cursor = 0;
    require(buffer->GetCurrentPosition(&cursor, nullptr) == DS_OK && cursor == 2,
            "render ahead does not advance the playback cursor");
    ticks = 100500;
    require(buffer->GetCurrentPosition(&cursor, nullptr) == DS_OK && cursor == 3,
            "consumption advances the cursor");
    require(buffer->Release() == 0, "release playing voice");
    block.fill(0);
    SoftwareAudioBuffer::MixAll(block, 300000);
    require(block[1] == 0, "released buffer leaves mixer");

    device = XTL::CreateSoftwareHostDevice([] { return ticks; });
    require(device && device->CreateSoundBuffer(&descriptor, &buffer, nullptr) == DS_OK,
            "new buffer with queued audio");
    require(buffer->Lock(0, 4, &first, &head, nullptr, nullptr, 0) == DS_OK, "one-shot lock");
    std::memset(first, 192, head);
    require(buffer->Play(0, 0, 0) == DS_OK, "play without explicit guest unlock");
    ticks = 300000;
    DWORD status = 0;
    require(buffer->GetStatus(&status) == DS_OK && status != 0, "queued silence delays completion");
    SoftwareAudioBuffer::MixAll(block, 400000);
    require(block[0] == 0.5f && block[7] == 0.5f && block[8] == 0, "short one-shot");
    ticks += 1000;
    require(buffer->GetStatus(&status) == DS_OK && status == 0, "one-shot completed");
    // At half speed, interpolate the last loop sample toward the loop
    // start. Neither the attack nor the trailing sample repeats.
    require(buffer->Lock(0, 4, &first, &head, nullptr, nullptr, 0) == DS_OK, "loop lock");
    const std::uint8_t samples[] = { 0, 64, 192, 255 };
    std::memcpy(first, samples, sizeof(samples));
    require(XTL::SetSoftwareLoopRegion(buffer, 1, 2) == DS_OK &&
                XTL::SetSoftwareLoopRegion(buffer, 2, 3) == DSERR_INVALIDPARAM,
            "invalid loop leaves region unchanged");
    require(buffer->SetFrequency(24000) == DS_OK && buffer->SetCurrentPosition(0) == DS_OK &&
                buffer->Play(0, 0, DSBPLAY_LOOPING) == DS_OK,
            "start loop with attack");
    block.fill(0);
    SoftwareAudioBuffer::MixAll(block, 500000);
    require(block[0] == -1 && block[4] == -0.5f && block[8] == 0.5f &&
                block[10] == 0 && block[12] == -0.5f && block[16] == 0.5f,
            "intro once and interpolation across the loop");
    ticks = 500000;
    DWORD write = 0;
    require(buffer->GetCurrentPosition(&cursor, &write) == DS_OK && cursor == 2 && write == 2,
            "play and mix cursors agree after multiple wraps");
    require(buffer->SetCurrentPosition(0) == DS_OK && buffer->Play(0, 0, 0) == DS_OK,
            "disable looping");
    block.fill(0);
    SoftwareAudioBuffer::MixAll(block, 600000);
    require(block[12] == 127.0f / 128 && block[16] == 0, "one-shot includes the tail");
    buffer->Release();
    device->Release();
}
} // namespace

int main()
{
    try
    {
        CheckBufferUpload();
        CheckMixedPlayback();
        XTL::IDirectSound8* device = XTL::CreateNullHostDevice();
        require(device != nullptr, "null host device creation");

        XTL::IDirectSound* baseDevice = nullptr;
        require(SUCCEEDED(device->QueryInterface(
                    XTL::IID_IDirectSound, reinterpret_cast<void**>(&baseDevice))) &&
                    baseDevice != nullptr,
                "IDirectSound query");
        baseDevice->Release();

        WAVEFORMATEX format = {};
        format.wFormatTag = WAVE_FORMAT_PCM;
        format.nChannels = 1;
        format.nSamplesPerSec = 48000;
        format.wBitsPerSample = 16;
        format.nBlockAlign = 2;
        format.nAvgBytesPerSec = 96000;

        XTL::DSBUFFERDESC descriptor = MakeDescriptor(&format, 4096);
        XTL::IDirectSoundBuffer* buffer = nullptr;
        require(SUCCEEDED(device->CreateSoundBuffer(&descriptor, &buffer, nullptr)) &&
                    buffer != nullptr,
                "create sound buffer");

        WAVEFORMATEX averageMismatch = format;
        averageMismatch.nChannels = 2;
        averageMismatch.nSamplesPerSec = 44100;
        averageMismatch.nBlockAlign = 4;
        averageMismatch.nAvgBytesPerSec = 44100;
        XTL::DSBUFFERDESC mismatchDescriptor = MakeDescriptor(&averageMismatch, 88200);
        XTL::IDirectSoundBuffer* mismatchBuffer = nullptr;
        require(SUCCEEDED(device->CreateSoundBuffer(&mismatchDescriptor, &mismatchBuffer, nullptr)) &&
                    mismatchBuffer != nullptr,
                "average-rate mismatch uses valid PCM timing fields");
        mismatchBuffer->Release();

        XTL::DSBCAPS caps = {};
        caps.dwSize = sizeof(caps);
        require(SUCCEEDED(buffer->GetCaps(&caps)), "GetCaps");
        require(caps.dwBufferBytes == 4096 &&
                    (caps.dwFlags & DSBCAPS_CTRLPOSITIONNOTIFY) != 0,
                "GetCaps values");

        void* first = nullptr;
        DWORD firstBytes = 0;
        void* second = nullptr;
        DWORD secondBytes = 0;
        require(SUCCEEDED(buffer->Lock(0, 0, &first, &firstBytes, &second, &secondBytes,
                                       DSBLOCK_ENTIREBUFFER)) &&
                    first != nullptr && firstBytes == 4096 && second == nullptr,
                "Lock entire buffer");
        std::memset(first, 0x5A, firstBytes);
        require(SUCCEEDED(buffer->Unlock(first, firstBytes, second, secondBytes)), "Unlock");

        require(SUCCEEDED(buffer->SetVolume(-1000)), "SetVolume");
        LONG volume = 1;
        require(SUCCEEDED(buffer->GetVolume(&volume)) && volume == -1000, "GetVolume");
        require(FAILED(buffer->SetVolume(DSBVOLUME_MIN - 1)), "out-of-range volume rejected");

        require(SUCCEEDED(buffer->SetPan(500)), "SetPan");
        LONG pan = 0;
        require(SUCCEEDED(buffer->GetPan(&pan)) && pan == 500, "GetPan");
        require(FAILED(buffer->SetPan(DSBPAN_RIGHT + 1)), "out-of-range pan rejected");

        require(SUCCEEDED(buffer->SetFrequency(22050)), "SetFrequency");
        DWORD frequency = 0;
        require(SUCCEEDED(buffer->GetFrequency(&frequency)) && frequency == 22050,
                "GetFrequency");
        require(FAILED(buffer->SetFrequency(DSBFREQUENCY_MIN - 1)), "out-of-range frequency rejected");

        require(SUCCEEDED(buffer->Play(0, 0, DSBPLAY_LOOPING)), "Play");
        DWORD status = 0;
        require(SUCCEEDED(buffer->GetStatus(&status)) &&
                    (status & (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING)) ==
                        (DSBSTATUS_PLAYING | DSBSTATUS_LOOPING),
                "playing status");
        require(SUCCEEDED(buffer->Stop()), "Stop");
        require(SUCCEEDED(buffer->GetStatus(&status)) && status == 0, "stopped status");

        require(SUCCEEDED(buffer->SetCurrentPosition(64)), "SetCurrentPosition");
        DWORD play = 0;
        DWORD write = 0;
        require(SUCCEEDED(buffer->GetCurrentPosition(&play, &write)) && play == 64 && write == 64,
                "GetCurrentPosition");

        // A full WAVEFORMATEXTENSIBLE (cbSize 22) round-trips intact; a buffer
        // sized only for WAVEFORMATEX is rejected instead of truncating.
        std::uint8_t extensible[sizeof(WAVEFORMATEX) + 22] = {};
        auto* ext = reinterpret_cast<WAVEFORMATEX*>(extensible);
        ext->wFormatTag = static_cast<WORD>(0xFFFE);
        ext->nChannels = 2;
        ext->nSamplesPerSec = 48000;
        ext->wBitsPerSample = 16;
        ext->nBlockAlign = 4;
        ext->nAvgBytesPerSec = 192000;
        ext->cbSize = 22;
        const std::uint16_t validBits = 16;
        const std::uint32_t channelMask = 3;
        std::memcpy(extensible + 18, &validBits, sizeof(validBits));
        std::memcpy(extensible + 20, &channelMask, sizeof(channelMask));
        for(std::size_t i = 24; i < sizeof(extensible); ++i)
        {
            extensible[i] = static_cast<std::uint8_t>(i);
        }

        XTL::DSBUFFERDESC extDescriptor = MakeDescriptor(ext, 4096);
        XTL::IDirectSoundBuffer* extBuffer = nullptr;
        require(SUCCEEDED(device->CreateSoundBuffer(&extDescriptor, &extBuffer, nullptr)) &&
                    extBuffer != nullptr,
                "create extensible buffer");
        WAVEFORMATEX shortFormat = {};
        DWORD written = 0;
        require(extBuffer->GetFormat(&shortFormat, sizeof(shortFormat), &written) ==
                        DSERR_INVALIDPARAM &&
                    written == sizeof(extensible),
                "short GetFormat buffer rejected");
        std::uint8_t roundTrip[sizeof(extensible) + 8] = {};
        require(SUCCEEDED(extBuffer->GetFormat(
                    reinterpret_cast<WAVEFORMATEX*>(roundTrip), sizeof(roundTrip), &written)) &&
                    written == sizeof(extensible) &&
                    std::memcmp(roundTrip, extensible, sizeof(extensible)) == 0,
                "GetFormat round trip");

        // Notification positions validate count and pointer before reading.
        HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        require(event != nullptr, "event creation");
        XTL::IDirectSoundNotify* notify = nullptr;
        require(SUCCEEDED(extBuffer->QueryInterface(
                    XTL::IID_IDirectSoundNotify, reinterpret_cast<void**>(&notify))) &&
                    notify != nullptr,
                "IDirectSoundNotify query");
        XTL::DSBPOSITIONNOTIFY position = {};
        position.dwOffset = cxbx::audio::kAudioNotifyStop;
        position.hEventNotify = event;
        require(notify->SetNotificationPositions(1, &position) == DS_OK, "set notification");
        require(notify->SetNotificationPositions(
                    cxbx::audio::kAudioMaxNotifications + 1, &position) ==
                    DSERR_INVALIDPARAM,
                "notification count limit");
        require(notify->SetNotificationPositions(
                    1, reinterpret_cast<XTL::LPCDSBPOSITIONNOTIFY>(static_cast<std::uintptr_t>(0x10))) ==
                    DSERR_INVALIDPARAM,
                "unreadable notification pointer");
        HANDLE observer = nullptr;
        require(DuplicateHandle(GetCurrentProcess(), event, GetCurrentProcess(), &observer,
                                0, FALSE, DUPLICATE_SAME_ACCESS),
                "retain observer");
        CloseHandle(event);
        position.hEventNotify = nullptr;
        require(notify->SetNotificationPositions(1, &position) == DSERR_INVALIDPARAM,
                "invalid replacement rejected");
        require(extBuffer->Play(0, 0, DSBPLAY_LOOPING) == DS_OK && extBuffer->Stop() == DS_OK &&
                    WaitForSingleObject(observer, 1000) == WAIT_OBJECT_0,
                "notification survives caller close and failed replacement");
        CloseHandle(observer);
        require(notify->SetNotificationPositions(0, nullptr) == DS_OK, "clear notifications");
        notify->Release();

        extBuffer->Release();

        XTL::IDirectSoundBuffer* rejected = nullptr;
        XTL::DSBUFFERDESC invalid = MakeDescriptor(nullptr, 4096);
        require(device->CreateSoundBuffer(&invalid, &rejected, nullptr) == DSERR_INVALIDPARAM &&
                    rejected == nullptr,
                "missing format rejected");
        require(device->CreateSoundBuffer(nullptr, nullptr, nullptr) == E_POINTER,
                "null output rejected");

        require(buffer->Release() == 0, "buffer release");
        require(device->Release() == 0, "device release");
        return 0;
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

