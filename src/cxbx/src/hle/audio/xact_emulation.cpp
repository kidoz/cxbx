// Xbox Audio Creation Tool engine lifecycle HLE.
#define _XBOXKRNL_LOCAL_

#include "fs_emulation.h"
#include "dsound_voice.h"
#include "guest_memory_range.h"
#include "win32/native_file.h"

#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include "core/xbox_adpcm_decoder.h"
#include "core/xact_parameter.h"
#include <new>

namespace XTL
{
#include "xact_emulation.h"
#include "dsound_emulation.h"
}; // namespace XTL

struct XactNotificationRegistration;
struct XactQueuedNotification;

struct XTL::X_XACTEngine
{
    X_XACT_RUNTIME_PARAMETERS Parameters;
    ULONG ReferenceCount;
    LONG MasterVolume;
    X_XACTSoundSource* Sources;
    X_XACTWaveBank* WaveBanks;
    X_XACTSoundBank* SoundBanks;
    XactNotificationRegistration* NotificationRegistrations;
    XactQueuedNotification* NotificationHead;
    XactQueuedNotification* NotificationTail;
    DWORD NotificationCount;
    X_XACTEngine* Next;
};

struct XTL::X_XACTSoundSource
{
    X_XACTEngine* Engine = nullptr;
    ULONG ReferenceCount = 0;
    X_DSMixBinState Routing{};
    DWORD Frequency = 0;
    X_XACTSoundSource* Next = nullptr;
};

struct XTL::X_XACTWaveBank
{
    X_XACTEngine* Engine;
    const BYTE* Data;
    DWORD Size;
    X_XACTWaveBank* Next;
    cxbx::platform::ReadOnlyFileView File;
};

struct XTL::X_XACTSoundBank
{
    X_XACTEngine* Engine;
    const BYTE* Data;
    DWORD Size;
    ULONG ReferenceCount;
    cxbx::audio::XactVolumeCurve Curve;
    cxbx::audio::XactParameter Parameter;
    X_XACTSoundCue* Cues;
    X_XACTSoundBank* Next;
};

struct XTL::X_XACTSoundCue
{
    X_XACTSoundBank* SoundBank;
    DWORD CueIndex;
    DWORD Flags;
    X_XACTSoundSource* Source;
    WORD Channels;
    IDirectSoundBuffer* HostBuffer;
    cxbx::audio::XactParameter Parameter;
    bool Playing;
    X_XACTSoundCue* Next;
};

struct XactNotificationRegistration
{
    XTL::X_XACT_NOTIFICATION_DESCRIPTION Description;
    XactNotificationRegistration* Next;
};

struct XactQueuedNotification
{
    XTL::X_XACT_NOTIFICATION Notification;
    XactQueuedNotification* Next;
};

namespace
{
constexpr DWORD XactWaveBankSignature = 0x444E4257; // "WBND" in guest memory.
constexpr DWORD XactWaveBankVersion = 3;
constexpr DWORD XactWaveBankHeaderSize = 40;
constexpr DWORD XactWaveBankDataSize = 40;
constexpr DWORD XactWaveBankEntrySize = 24;
constexpr DWORD XactWaveBankCompactEntrySize = 4;
constexpr DWORD XactWaveBankSegmentCount = 4;
constexpr DWORD XactWaveBankBankDataSegment = 0;
constexpr DWORD XactWaveBankMetadataSegment = 1;
constexpr DWORD XactWaveBankEntryNamesSegment = 2;
constexpr DWORD XactWaveBankWaveDataSegment = 3;
constexpr DWORD XactWaveBankTypeMask = 0x00000001;
constexpr DWORD XactWaveBankEntryNamesFlag = 0x00010000;
constexpr DWORD XactWaveBankCompactFlag = 0x00020000;
constexpr DWORD XactWaveBankMinimumAlignment = 4;
constexpr DWORD XactSoundBankSignature = 0x4B424453; // "SDBK" in guest memory.
constexpr WORD XactSoundBankVersion = 11;
constexpr DWORD XactSoundBankHeaderSize = 0x3C;
constexpr DWORD XactSoundBankCueTableOffset = 0x38;
constexpr DWORD XactSoundBankCueEntrySize = 0x14;
constexpr DWORD XactSoundBankNamesUnavailableFlag = 0x00000001;
constexpr DWORD XactSoundBankInvalidCueIndex = 0xFFFFFFFF;
constexpr DWORD XactSoundBankWaveBankNameSize = 0x10;
constexpr DWORD XactSoundBankDirectSoundFlag = 0x08;
constexpr DWORD XactSoundBankSoundFlagMask = 0x18;
constexpr DWORD XactSoundCueAutoReleaseFlag = 0x0001;
constexpr WORD XactNotificationStop = 1;
constexpr WORD XactNotificationPersistentFlag = 0x8000;
constexpr WORD XactNotificationUseWaveBankFlag = 0x0001;
constexpr WORD XactNotificationUseSoundCueIndexFlag = 0x0002;
constexpr WORD XactNotificationUseSoundCueInstanceFlag = 0x0004;
constexpr WORD XactNotificationFilterMask = 0x0007;
constexpr WORD XactNotificationSoundCueDestroyedFlag = 0x0008;
constexpr DWORD XactDefaultNotificationCapacity = 64;

struct XactWaveBankRegion
{
    DWORD Offset;
    DWORD Length;
};

std::mutex g_XactEngineMutex;
XTL::X_XACTEngine* g_XactEngines = nullptr;

bool ReadXactDword(
    const BYTE* data,
    DWORD size,
    DWORD offset,
    DWORD* value)
{
    if(offset > size || sizeof(*value) > size - offset)
    {
        return false;
    }

    std::memcpy(value, data + offset, sizeof(*value));
    return true;
}

bool ReadXactWord(
    const BYTE* data,
    DWORD size,
    DWORD offset,
    WORD* value)
{
    if(offset > size || sizeof(*value) > size - offset)
    {
        return false;
    }

    std::memcpy(value, data + offset, sizeof(*value));
    return true;
}

bool ReadWaveBankRegion(
    const BYTE* data,
    DWORD size,
    DWORD index,
    XactWaveBankRegion* region)
{
    const DWORD regionOffset = 8 + index * 8;
    return ReadXactDword(data, size, regionOffset, &region->Offset) &&
           ReadXactDword(data, size, regionOffset + 4, &region->Length);
}

bool IsWaveBankRegionValid(const XactWaveBankRegion& region, DWORD size)
{
    return region.Offset <= size && region.Length <= size - region.Offset;
}

bool IsWaveBankFormatValid(DWORD format)
{
    const DWORD formatTag = format & 0x3u;
    const DWORD channels = (format >> 2u) & 0x7u;
    const DWORD samplesPerSecond = (format >> 5u) & 0x03FFFFFFu;
    return formatTag <= 2 && channels > 0 && channels <= 6 &&
           samplesPerSecond > 0;
}

bool IsWaveBankEntryValid(
    const BYTE* data,
    DWORD size,
    DWORD entryOffset,
    const XactWaveBankRegion& waveData)
{
    DWORD format = 0;
    DWORD playOffset = 0;
    DWORD playLength = 0;
    DWORD loopOffset = 0;
    DWORD loopLength = 0;
    if(!ReadXactDword(data, size, entryOffset + 4, &format) ||
       !ReadXactDword(data, size, entryOffset + 8, &playOffset) ||
       !ReadXactDword(data, size, entryOffset + 12, &playLength) ||
       !ReadXactDword(data, size, entryOffset + 16, &loopOffset) ||
       !ReadXactDword(data, size, entryOffset + 20, &loopLength))
    {
        return false;
    }

    if(!IsWaveBankFormatValid(format))
    {
        return false;
    }
    if(playOffset > waveData.Length || playLength > waveData.Length - playOffset)
    {
        return false;
    }
    return loopOffset <= playLength && loopLength <= playLength - loopOffset;
}

bool IsWaveBankValid(const BYTE* data, DWORD size, bool streamed)
{
    if(data == nullptr || size < XactWaveBankHeaderSize)
    {
        return false;
    }

    DWORD signature = 0;
    DWORD version = 0;
    if(!ReadXactDword(data, size, 0, &signature) ||
       !ReadXactDword(data, size, 4, &version) ||
       signature != XactWaveBankSignature || version != XactWaveBankVersion)
    {
        return false;
    }

    XactWaveBankRegion segments[XactWaveBankSegmentCount] = {};
    for(DWORD index = 0; index < XactWaveBankSegmentCount; ++index)
    {
        if(!ReadWaveBankRegion(data, size, index, &segments[index]) ||
           !IsWaveBankRegionValid(segments[index], size))
        {
            return false;
        }
    }

    const XactWaveBankRegion& bankData =
        segments[XactWaveBankBankDataSegment];
    const XactWaveBankRegion& metadata =
        segments[XactWaveBankMetadataSegment];
    const XactWaveBankRegion& entryNames =
        segments[XactWaveBankEntryNamesSegment];
    const XactWaveBankRegion& waveData =
        segments[XactWaveBankWaveDataSegment];
    if(bankData.Length < XactWaveBankDataSize)
    {
        return false;
    }

    DWORD flags = 0;
    DWORD entryCount = 0;
    DWORD metadataElementSize = 0;
    DWORD entryNameElementSize = 0;
    DWORD alignment = 0;
    if(!ReadXactDword(data, size, bankData.Offset, &flags) ||
       !ReadXactDword(data, size, bankData.Offset + 4, &entryCount) ||
       !ReadXactDword(
           data, size, bankData.Offset + 24, &metadataElementSize) ||
       !ReadXactDword(
           data, size, bankData.Offset + 28, &entryNameElementSize) ||
       !ReadXactDword(data, size, bankData.Offset + 32, &alignment))
    {
        return false;
    }
    if(((flags & XactWaveBankTypeMask) != 0) != streamed ||
       alignment < XactWaveBankMinimumAlignment ||
       (alignment & (alignment - 1)) != 0)
    {
        return false;
    }

    const bool compact = (flags & XactWaveBankCompactFlag) != 0;
    const DWORD minimumMetadataSize = compact ? XactWaveBankCompactEntrySize
                                              : XactWaveBankEntrySize;
    if(metadataElementSize < minimumMetadataSize ||
       entryCount > metadata.Length / metadataElementSize)
    {
        return false;
    }
    if((flags & XactWaveBankEntryNamesFlag) != 0 &&
       (entryNameElementSize == 0 ||
        entryCount > entryNames.Length / entryNameElementSize))
    {
        return false;
    }

    if(compact)
    {
        DWORD compactFormat = 0;
        return ReadXactDword(
                   data, size, bankData.Offset + 36, &compactFormat) &&
               IsWaveBankFormatValid(compactFormat);
    }

    for(DWORD index = 0; index < entryCount; ++index)
    {
        const DWORD entryOffset =
            metadata.Offset + index * metadataElementSize;
        if(!IsWaveBankEntryValid(data, size, entryOffset, waveData))
        {
            return false;
        }
    }
    return true;
}

bool FixedXactNameEquals(
    const BYTE* left,
    const BYTE* right,
    DWORD length)
{
    return std::memcmp(left, right, length) == 0;
}

bool ResolveWaveBankEntry(
    XTL::X_XACTWaveBank* waveBank,
    DWORD waveEntryIndex,
    WAVEFORMATEX* format,
    const BYTE** audioData,
    DWORD* audioSize,
    bool* compressed)
{
    XactWaveBankRegion bankData = {};
    XactWaveBankRegion metadata = {};
    XactWaveBankRegion waveData = {};
    if(!ReadWaveBankRegion(
           waveBank->Data,
           waveBank->Size,
           XactWaveBankBankDataSegment,
           &bankData) ||
       !ReadWaveBankRegion(
           waveBank->Data,
           waveBank->Size,
           XactWaveBankMetadataSegment,
           &metadata) ||
       !ReadWaveBankRegion(
           waveBank->Data,
           waveBank->Size,
           XactWaveBankWaveDataSegment,
           &waveData))
    {
        return false;
    }

    DWORD flags = 0;
    DWORD entryCount = 0;
    DWORD metadataElementSize = 0;
    if(!ReadXactDword(
           waveBank->Data, waveBank->Size, bankData.Offset, &flags) ||
       !ReadXactDword(
           waveBank->Data,
           waveBank->Size,
           bankData.Offset + 4,
           &entryCount) ||
       !ReadXactDword(
           waveBank->Data,
           waveBank->Size,
           bankData.Offset + 24,
           &metadataElementSize) ||
       (flags & XactWaveBankCompactFlag) != 0 ||
       metadataElementSize < XactWaveBankEntrySize ||
       waveEntryIndex >= entryCount)
    {
        return false;
    }

    const DWORD entryOffset =
        metadata.Offset + waveEntryIndex * metadataElementSize;
    DWORD encodedFormat = 0;
    DWORD playOffset = 0;
    DWORD playLength = 0;
    if(!ReadXactDword(
           waveBank->Data,
           waveBank->Size,
           entryOffset + 4,
           &encodedFormat) ||
       !ReadXactDword(
           waveBank->Data,
           waveBank->Size,
           entryOffset + 8,
           &playOffset) ||
       !ReadXactDword(
           waveBank->Data,
           waveBank->Size,
           entryOffset + 12,
           &playLength) ||
       (encodedFormat & 3u) > 1u || playLength == 0 ||
       playOffset > waveData.Length ||
       playLength > waveData.Length - playOffset)
    {
        return false;
    }

    const WORD channels = static_cast<WORD>((encodedFormat >> 2u) & 0x7u);
    const DWORD samplesPerSecond =
        (encodedFormat >> 5u) & 0x03FFFFFFu;
    const bool adpcm = (encodedFormat & 3u) == 1;
    const WORD bitsPerSample =
        adpcm || (encodedFormat & 0x80000000u) != 0 ? 16 : 8;
    const WORD blockAlign =
        static_cast<WORD>(channels * bitsPerSample / 8);
    if(channels == 0 || samplesPerSecond == 0 || blockAlign == 0 ||
       (adpcm ? cxbx::audio::XboxAdpcmDecodedBytes(playLength, channels) == 0
              : playLength % blockAlign != 0))
    {
        return false;
    }

    *format = {};
    format->wFormatTag = WAVE_FORMAT_PCM;
    format->nChannels = channels;
    format->nSamplesPerSec = samplesPerSecond;
    format->nBlockAlign = blockAlign;
    format->nAvgBytesPerSec = samplesPerSecond * blockAlign;
    format->wBitsPerSample = bitsPerSample;
    format->cbSize = 0;
    *audioData = waveBank->Data + waveData.Offset + playOffset;
    *audioSize = playLength;
    *compressed = adpcm;
    return true;
}

bool ResolveSoundCueAudio(
    XTL::X_XACTSoundBank* soundBank,
    DWORD cueIndex,
    WAVEFORMATEX* format,
    const BYTE** audioData,
    DWORD* audioSize,
    bool* compressed)
{
    WORD cueCount = 0;
    if(!ReadXactWord(
           soundBank->Data, soundBank->Size, 0x1E, &cueCount) ||
       cueIndex >= cueCount)
    {
        return false;
    }

    const DWORD cueEntryOffset =
        XactSoundBankCueTableOffset +
        cueIndex * XactSoundBankCueEntrySize;
    WORD soundIndex = 0;
    if(!ReadXactWord(
           soundBank->Data,
           soundBank->Size,
           cueEntryOffset + 2,
           &soundIndex))
    {
        return false;
    }

    const DWORD soundEntryOffset =
        XactSoundBankCueTableOffset +
        (static_cast<DWORD>(cueCount) + soundIndex) *
            XactSoundBankCueEntrySize;
    DWORD packedWaveIndex = 0;
    if(soundEntryOffset > soundBank->Size ||
       XactSoundBankCueEntrySize > soundBank->Size - soundEntryOffset ||
       !ReadXactDword(
           soundBank->Data,
           soundBank->Size,
           soundEntryOffset,
           &packedWaveIndex) ||
       soundBank->Data[soundEntryOffset + 8] != 1)
    {
        return false;
    }
    if((soundBank->Data[soundEntryOffset + 0x0B] & XactSoundBankSoundFlagMask) != XactSoundBankDirectSoundFlag)
    {
        if(!soundBank->Curve.count || soundIndex != 0)
            return false;
        packedWaveIndex = soundBank->Curve.wave;
    }

    const DWORD waveEntryIndex = packedWaveIndex & 0xFFFFu;
    const DWORD waveBankIndex = packedWaveIndex >> 16u;
    DWORD waveBankNamesOffset = 0;
    WORD waveBankCount = 0;
    if(!ReadXactDword(
           soundBank->Data,
           soundBank->Size,
           0x08,
           &waveBankNamesOffset) ||
       !ReadXactWord(
           soundBank->Data,
           soundBank->Size,
           0x22,
           &waveBankCount) ||
       waveBankIndex >= waveBankCount ||
       waveBankNamesOffset > soundBank->Size ||
       XactSoundBankWaveBankNameSize >
           soundBank->Size - waveBankNamesOffset ||
       waveBankIndex >
           (soundBank->Size - waveBankNamesOffset -
            XactSoundBankWaveBankNameSize) /
               XactSoundBankWaveBankNameSize)
    {
        return false;
    }

    const BYTE* waveBankName =
        soundBank->Data + waveBankNamesOffset +
        waveBankIndex * XactSoundBankWaveBankNameSize;
    for(XTL::X_XACTWaveBank* waveBank = soundBank->Engine->WaveBanks;
        waveBank != nullptr;
        waveBank = waveBank->Next)
    {
        XactWaveBankRegion bankData = {};
        if(ReadWaveBankRegion(
               waveBank->Data,
               waveBank->Size,
               XactWaveBankBankDataSegment,
               &bankData) &&
           bankData.Length >= XactWaveBankDataSize &&
           FixedXactNameEquals(
               waveBankName,
               waveBank->Data + bankData.Offset + 8,
               XactSoundBankWaveBankNameSize))
        {
            return ResolveWaveBankEntry(
                waveBank, waveEntryIndex, format, audioData, audioSize, compressed);
        }
    }
    return false;
}

bool GetSoundBankSize(const BYTE* data, DWORD size, DWORD* soundBankSize)
{
    if(data == nullptr || size < XactSoundBankHeaderSize)
    {
        return false;
    }

    DWORD signature = 0;
    WORD version = 0;
    DWORD declaredSize = 0;
    DWORD flags = 0;
    WORD cueCount = 0;
    if(!ReadXactDword(data, size, 0x00, &signature) ||
       !ReadXactWord(data, size, 0x04, &version) ||
       !ReadXactDword(data, size, 0x14, &declaredSize) ||
       !ReadXactDword(data, size, 0x18, &flags) ||
       !ReadXactWord(data, size, 0x1E, &cueCount) ||
       signature != XactSoundBankSignature ||
       version != XactSoundBankVersion ||
       declaredSize < XactSoundBankHeaderSize || declaredSize > size ||
       cueCount >
           (declaredSize - XactSoundBankHeaderSize) /
               XactSoundBankCueEntrySize)
    {
        return false;
    }

    if((flags & XactSoundBankNamesUnavailableFlag) == 0)
    {
        for(DWORD index = 0; index < cueCount; ++index)
        {
            DWORD nameOffset = 0;
            const DWORD cueOffset =
                XactSoundBankHeaderSize + index * XactSoundBankCueEntrySize;
            if(!ReadXactDword(data, declaredSize, cueOffset, &nameOffset) ||
               nameOffset >= declaredSize ||
               std::memchr(
                   data + nameOffset, '\0', declaredSize - nameOffset) ==
                   nullptr)
            {
                return false;
            }
        }
    }

    *soundBankSize = declaredSize;
    return true;
}

XTL::X_XACTEngine* FindXactEngine(XTL::X_XACTEngine* engine)
{
    for(XTL::X_XACTEngine* current = g_XactEngines;
        current != nullptr;
        current = current->Next)
    {
        if(current == engine)
        {
            return current;
        }
    }
    return nullptr;
}

XTL::X_XACTSoundBank* FindXactSoundBank(XTL::X_XACTSoundBank* soundBank)
{
    for(XTL::X_XACTEngine* engine = g_XactEngines;
        engine != nullptr;
        engine = engine->Next)
    {
        for(XTL::X_XACTSoundBank* current = engine->SoundBanks;
            current != nullptr;
            current = current->Next)
        {
            if(current == soundBank)
            {
                return current;
            }
        }
    }
    return nullptr;
}

XTL::X_XACTSoundCue* FindXactSoundCue(XTL::X_XACTSoundCue* soundCue)
{
    for(XTL::X_XACTEngine* engine = g_XactEngines;
        engine != nullptr;
        engine = engine->Next)
    {
        for(XTL::X_XACTSoundBank* soundBank = engine->SoundBanks;
            soundBank != nullptr;
            soundBank = soundBank->Next)
        {
            for(XTL::X_XACTSoundCue* cue = soundBank->Cues;
                cue != nullptr;
                cue = cue->Next)
            {
                if(cue == soundCue)
                {
                    return cue;
                }
            }
        }
    }
    return nullptr;
}

bool IsNotificationDescriptionEqual(
    const XTL::X_XACT_NOTIFICATION_DESCRIPTION& left,
    const XTL::X_XACT_NOTIFICATION_DESCRIPTION& right)
{
    return left.wType == right.wType && left.wFlags == right.wFlags &&
           left.u.pSoundBank == right.u.pSoundBank &&
           left.dwSoundCueIndex == right.dwSoundCueIndex &&
           left.pSoundCue == right.pSoundCue &&
           left.pvContext == right.pvContext &&
           left.hEvent == right.hEvent;
}

bool DoesNotificationMatchDescription(
    const XTL::X_XACT_NOTIFICATION& notification,
    const XTL::X_XACT_NOTIFICATION_DESCRIPTION* description)
{
    if(description == nullptr)
    {
        return true;
    }
    if(notification.Header.wType != description->wType)
    {
        return false;
    }

    const WORD filters = description->wFlags & XactNotificationFilterMask;
    if((filters & XactNotificationUseWaveBankFlag) != 0 &&
       notification.Header.u.pWaveBank != description->u.pWaveBank)
    {
        return false;
    }
    if((filters & XactNotificationUseSoundCueIndexFlag) != 0 &&
       (notification.Header.u.pSoundBank != description->u.pSoundBank ||
        notification.Header.dwSoundCueIndex !=
            description->dwSoundCueIndex))
    {
        return false;
    }
    return (filters & XactNotificationUseSoundCueInstanceFlag) == 0 ||
           notification.Header.pSoundCue == description->pSoundCue;
}

bool DoesRegistrationMatchCue(
    const XactNotificationRegistration& registration,
    const XTL::X_XACTSoundCue& cue)
{
    const XTL::X_XACT_NOTIFICATION_DESCRIPTION& description =
        registration.Description;
    if(description.wType != XactNotificationStop)
    {
        return false;
    }

    const WORD filters = description.wFlags & XactNotificationFilterMask;
    if((filters & XactNotificationUseSoundCueIndexFlag) != 0 &&
       (description.u.pSoundBank != cue.SoundBank ||
        description.dwSoundCueIndex != cue.CueIndex))
    {
        return false;
    }
    return (filters & XactNotificationUseSoundCueInstanceFlag) == 0 ||
           description.pSoundCue == &cue;
}

DWORD GetNotificationCapacity(const XTL::X_XACTEngine& engine)
{
    return engine.Parameters.dwMaxNotifications == 0
               ? XactDefaultNotificationCapacity
               : engine.Parameters.dwMaxNotifications;
}

void AppendNotificationLocked(
    XTL::X_XACTEngine* engine,
    XactQueuedNotification* queued)
{
    if(engine->NotificationTail != nullptr)
    {
        engine->NotificationTail->Next = queued;
    }
    else
    {
        engine->NotificationHead = queued;
    }
    engine->NotificationTail = queued;
    ++engine->NotificationCount;
}

void QueueStopNotificationsLocked(
    XTL::X_XACTSoundCue* cue,
    bool destroyed)
{
    XTL::X_XACTEngine* engine = cue->SoundBank->Engine;
    XactNotificationRegistration** link =
        &engine->NotificationRegistrations;
    while(*link != nullptr)
    {
        XactNotificationRegistration* registration = *link;
        if(!DoesRegistrationMatchCue(*registration, *cue))
        {
            link = &registration->Next;
            continue;
        }

        if(engine->NotificationCount >= GetNotificationCapacity(*engine))
        {
            link = &registration->Next;
            continue;
        }

        XactQueuedNotification* queued =
            new(std::nothrow) XactQueuedNotification{};
        if(queued == nullptr)
        {
            link = &registration->Next;
            continue;
        }

        queued->Notification.Header = registration->Description;
        queued->Notification.Header.u.pSoundBank = cue->SoundBank;
        queued->Notification.Header.dwSoundCueIndex = cue->CueIndex;
        queued->Notification.Header.pSoundCue = cue;
        if(destroyed)
        {
            queued->Notification.Header.wFlags |=
                XactNotificationSoundCueDestroyedFlag;
        }
        AppendNotificationLocked(engine, queued);

        if((registration->Description.wFlags &
            XactNotificationPersistentFlag) == 0)
        {
            *link = registration->Next;
            delete registration;
        }
        else
        {
            link = &registration->Next;
        }
    }
}

void RemoveQueuedNotificationLocked(
    XTL::X_XACTEngine* engine,
    XactQueuedNotification** link)
{
    XactQueuedNotification* removed = *link;
    *link = removed->Next;
    if(engine->NotificationTail == removed)
    {
        engine->NotificationTail = nullptr;
        for(XactQueuedNotification* current = engine->NotificationHead;
            current != nullptr;
            current = current->Next)
        {
            engine->NotificationTail = current;
        }
    }
    --engine->NotificationCount;
    delete removed;
}

void RemoveSoundBankNotificationsLocked(
    XTL::X_XACTEngine* engine,
    XTL::X_XACTSoundBank* soundBank)
{
    XactNotificationRegistration** registrationLink =
        &engine->NotificationRegistrations;
    while(*registrationLink != nullptr)
    {
        XactNotificationRegistration* registration = *registrationLink;
        if(registration->Description.u.pSoundBank == soundBank)
        {
            *registrationLink = registration->Next;
            delete registration;
        }
        else
        {
            registrationLink = &registration->Next;
        }
    }

    XactQueuedNotification** queuedLink = &engine->NotificationHead;
    while(*queuedLink != nullptr)
    {
        if((*queuedLink)->Notification.Header.u.pSoundBank == soundBank)
        {
            RemoveQueuedNotificationLocked(engine, queuedLink);
        }
        else
        {
            queuedLink = &(*queuedLink)->Next;
        }
    }
}

bool AddXactEngineReferenceLocked(XTL::X_XACTEngine* engine)
{
    if(engine->ReferenceCount == (std::numeric_limits<ULONG>::max)())
    {
        return false;
    }
    ++engine->ReferenceCount;
    return true;
}

XTL::X_XACTEngine* ReleaseXactEngineReferenceLocked(
    XTL::X_XACTEngine* engine,
    ULONG* referenceCount)
{
    if(engine->ReferenceCount > 1)
    {
        *referenceCount = --engine->ReferenceCount;
        return nullptr;
    }

    XTL::X_XACTEngine** link = &g_XactEngines;
    while(*link != nullptr && *link != engine)
    {
        link = &(*link)->Next;
    }
    if(*link == nullptr)
    {
        *referenceCount = 0;
        return nullptr;
    }

    *link = engine->Next;
    engine->ReferenceCount = 0;
    *referenceCount = 0;
    return engine;
}

void DestroyXactEngine(XTL::X_XACTEngine* engine)
{
    if(engine == nullptr)
    {
        return;
    }

    while(engine->NotificationRegistrations != nullptr)
    {
        XactNotificationRegistration* registration =
            engine->NotificationRegistrations;
        engine->NotificationRegistrations = registration->Next;
        delete registration;
    }
    while(engine->NotificationHead != nullptr)
    {
        XactQueuedNotification* queued = engine->NotificationHead;
        engine->NotificationHead = queued->Next;
        delete queued;
    }
    delete engine;
}

void DestroyXactCue(XTL::X_XACTSoundCue* cue)
{
    if(cue->HostBuffer != nullptr)
    {
        cue->HostBuffer->Stop();
        cue->HostBuffer->SetCurrentPosition(0);
        cue->HostBuffer->Release();
    }
    delete cue;
}

void DestroyXactCueList(XTL::X_XACTSoundCue* cues)
{
    while(cues != nullptr)
    {
        XTL::X_XACTSoundCue* next = cues->Next;
        DestroyXactCue(cues);
        cues = next;
    }
}

// Only compare guest handles against registered objects under g_XactEngineMutex.
XTL::X_XACTSoundSource** FindSourceLinkLocked(XTL::X_XACTSoundSource* source)
{
    for(auto* engine = g_XactEngines; engine; engine = engine->Next)
    {
        for(auto** link = &engine->Sources; *link; link = &(*link)->Next)
        {
            if(*link == source)
            {
                return link;
            }
        }
    }
    return nullptr;
}

void ApplySourceRouting(XTL::X_XACTSoundCue* cue)
{
    const LONG gain = (std::max)(static_cast<LONG>(DSBVOLUME_MIN),
                                 cue->SoundBank->Engine->MasterVolume + cue->Parameter.volume);
    if(!cue->Source)
    {
        cue->HostBuffer->SetVolume(gain);
        return;
    }
    auto routing = cue->Source->Routing;
    routing.volume = gain;
    routing.channels = cue->Channels;
    std::int32_t volume = 0;
    std::int32_t pan = 0;
    cxbx::audio::HostVoiceVolume(routing, cue->Channels, volume, pan);
    cue->HostBuffer->SetVolume(volume);
    cue->HostBuffer->SetPan(pan);
    if(cue->Source->Frequency)
    {
        cue->HostBuffer->SetFrequency(cue->Source->Frequency);
    }
}

HRESULT UpdateSourceRouting(XTL::X_XACTSoundSource* source,
                            const XTL::X_DSMIXBINS* bins, bool volumesOnly)
{
    const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
    if(!FindSourceLinkLocked(source))
    {
        return E_INVALIDARG;
    }
    HRESULT result = XTL::EmuDSoundSetVoiceMixBins(&source->Routing, bins, volumesOnly);
    if(SUCCEEDED(result))
    {
        for(auto* bank = source->Engine->SoundBanks; bank; bank = bank->Next)
        {
            for(auto* cue = bank->Cues; cue; cue = cue->Next)
            {
                if(cue->Source == source)
                {
                    ApplySourceRouting(cue);
                }
            }
        }
    }
    return result;
}

void StopSourceCuesLocked(XTL::X_XACTSoundSource* source, XTL::X_XACTSoundCue*& released)
{
    for(auto* bank = source->Engine->SoundBanks; bank; bank = bank->Next)
    {
        auto** link = &bank->Cues;
        while(*link)
        {
            auto* cue = *link;
            if(cue->Source != source)
            {
                link = &cue->Next;
                continue;
            }
            cue->Playing = false;
            QueueStopNotificationsLocked(cue, true);
            *link = cue->Next;
            cue->Next = released;
            released = cue;
        }
    }
}

HRESULT CreateXactCueLocked(
    XTL::X_XACTSoundBank* soundBank,
    const XTL::X_XACT_PREPARE_SOUNDCUE* prepareData,
    bool play,
    XTL::X_XACTSoundCue** soundCue)
{
    auto* source = prepareData->pSoundSource;
    if(source && (!FindSourceLinkLocked(source) || source->Engine != soundBank->Engine))
    {
        return E_INVALIDARG;
    }
    if(prepareData->pParameterControls != nullptr)
    {
        return E_NOTIMPL;
    }

    WAVEFORMATEX format = {};
    const BYTE* audioData = nullptr;
    DWORD audioSize = 0;
    WORD cueCount = 0;
    if(!ReadXactWord(
           soundBank->Data, soundBank->Size, 0x1E, &cueCount) ||
       prepareData->dwCueIndex >= cueCount)
    {
        return E_INVALIDARG;
    }
    bool compressed = false;
    if(!ResolveSoundCueAudio(
           soundBank,
           prepareData->dwCueIndex,
           &format,
           &audioData,
           &audioSize, &compressed))
    {
        return E_NOTIMPL;
    }

    // The host buffer copies the PCM bytes. Keep the registered wave bank
    // immutable and reject partial blocks before allocating decode storage.
    std::unique_ptr<BYTE[]> decoded;
    if(compressed)
    {
        const auto size = cxbx::audio::XboxAdpcmDecodedBytes(audioSize, format.nChannels);
        if(size == 0 || size > DSBSIZE_MAX)
        {
            return E_INVALIDARG;
        }
        decoded.reset(new(std::nothrow) BYTE[size]);
        if(!decoded)
        {
            return E_OUTOFMEMORY;
        }
        if(!cxbx::audio::DecodeXboxAdpcm(audioData, audioSize, format.nChannels,
                                         decoded.get(), size))
        {
            return E_INVALIDARG;
        }
        audioData = decoded.get();
        audioSize = static_cast<DWORD>(size);
    }

    XTL::X_XACTSoundCue* cue =
        new(std::nothrow) XTL::X_XACTSoundCue{};
    if(cue == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    HRESULT result = XTL::EmuDSoundCreateHostBuffer(
        &format, audioData, audioSize, &cue->HostBuffer);
    if(SUCCEEDED(result))
    {
        cue->SoundBank = soundBank;
        cue->Parameter = soundBank->Parameter;
        cue->Source = source;
        cue->Channels = format.nChannels;
        ApplySourceRouting(cue);
    }
    if(SUCCEEDED(result) && play)
    {
        result = cue->HostBuffer->SetCurrentPosition(0);
        if(SUCCEEDED(result))
        {
            result = cue->HostBuffer->Play(0, 0, 0);
        }
    }
    if(FAILED(result))
    {
        DestroyXactCue(cue);
        return result;
    }

    cue->CueIndex = prepareData->dwCueIndex;
    cue->Flags = prepareData->dwFlags;
    cue->Playing = play;
    cue->Next = soundBank->Cues;
    soundBank->Cues = cue;
    if(soundCue != nullptr)
    {
        *soundCue = cue;
    }
    return S_OK;
}
} // namespace

HRESULT WINAPI XTL::EmuXACTEngineCreate(
    const X_XACT_RUNTIME_PARAMETERS* pParams,
    X_XACTEngine** ppEngine)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ppEngine == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_POINTER;
    }
    *ppEngine = nullptr;

    if(pParams == nullptr || pParams->dwMax3DHwVoices > 64)
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }

    X_XACTEngine* engine = new(std::nothrow) X_XACTEngine{};
    if(engine == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_OUTOFMEMORY;
    }

    engine->Parameters = *pParams;
    engine->ReferenceCount = 1;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        engine->Next = g_XactEngines;
        g_XactEngines = engine;
    }
    *ppEngine = engine;

#ifdef _DEBUG_TRACE
    printf("EmuXact: created engine %p\n", static_cast<void*>(engine));
#endif

    EmuSwapFS(); // Xbox FS
    return S_OK;
}

VOID WINAPI XTL::EmuXACTEngineDoWork()
{
    // DirectSound owns stream progress. Its wrapper performs and balances the
    // required FS transitions itself.
    EmuDirectSoundDoWork();

    EmuSwapFS(); // Win2k/XP FS
    X_XACTSoundCue* releasedCues = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        for(X_XACTEngine* engine = g_XactEngines;
            engine != nullptr;
            engine = engine->Next)
        {
            for(X_XACTSoundBank* soundBank = engine->SoundBanks;
                soundBank != nullptr;
                soundBank = soundBank->Next)
            {
                soundBank->Parameter.Advance(soundBank->Curve);
                X_XACTSoundCue** link = &soundBank->Cues;
                while(*link != nullptr)
                {
                    X_XACTSoundCue* cue = *link;
                    if(cue->Parameter.Advance(soundBank->Curve))
                        ApplySourceRouting(cue);
                    DWORD status = 0;
                    if(!cue->Playing || cue->HostBuffer == nullptr ||
                       FAILED(cue->HostBuffer->GetStatus(&status)) ||
                       (status & DSBSTATUS_PLAYING) != 0)
                    {
                        link = &cue->Next;
                        continue;
                    }

                    cue->Playing = false;
                    const bool autorelease =
                        (cue->Flags & XactSoundCueAutoReleaseFlag) != 0;
                    QueueStopNotificationsLocked(cue, autorelease);
                    if(autorelease)
                    {
                        *link = cue->Next;
                        cue->Next = releasedCues;
                        releasedCues = cue;
                    }
                    else
                    {
                        link = &cue->Next;
                    }
                }
            }
        }
    }
    DestroyXactCueList(releasedCues);
    EmuSwapFS(); // Xbox FS
}

ULONG WINAPI XTL::EmuIXACTEngine_AddRef(X_XACTEngine* pEngine)
{
    EmuSwapFS(); // Win2k/XP FS

    ULONG referenceCount = 0;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            AddXactEngineReferenceLocked(engine);
            referenceCount = engine->ReferenceCount;
        }
    }

    EmuSwapFS(); // Xbox FS
    return referenceCount;
}

ULONG WINAPI XTL::EmuIXACTEngine_Release(X_XACTEngine* pEngine)
{
    EmuSwapFS(); // Win2k/XP FS

    ULONG referenceCount = 0;
    X_XACTEngine* releasedEngine = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            releasedEngine =
                ReleaseXactEngineReferenceLocked(engine, &referenceCount);
        }
    }

    DestroyXactEngine(releasedEngine);
    EmuSwapFS(); // Xbox FS
    return referenceCount;
}

HRESULT WINAPI XTL::EmuIXACTEngine_SetMasterVolume(X_XACTEngine* engine, WORD category, LONG volume)
{
    EmuSwapFS();
    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        if(FindXactEngine(engine) && volume >= DSBVOLUME_MIN && volume <= DSBVOLUME_MAX)
        {
            // Category metadata is not decoded by the PCM bank reader.
            result = E_NOTIMPL;
            if(category == 0xFF) // XACT_CATEGORY_INDEX_UNUSED
            {
                engine->MasterVolume = volume;
                for(auto* bank = engine->SoundBanks; bank; bank = bank->Next)
                {
                    for(auto* cue = bank->Cues; cue; cue = cue->Next)
                    {
                        ApplySourceRouting(cue);
                    }
                }
                result = S_OK;
            }
        }
    }
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_CreateSoundSource(
    X_XACTEngine* engine, DWORD flags, X_XACTSoundSource** output)
{
    EmuSwapFS();
    HRESULT result = E_POINTER;
    if(output)
    {
        *output = nullptr;
        result = E_INVALIDARG;
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        if(FindXactEngine(engine) && flags == 1) // XACT_FLAG_SOUNDSOURCE_2D
        {
            auto* source = new(std::nothrow) X_XACTSoundSource{};
            if(source && AddXactEngineReferenceLocked(engine))
            {
                source->Engine = engine;
                source->ReferenceCount = 1;
                cxbx::audio::SetMixBins(source->Routing, nullptr, 0);
                source->Next = engine->Sources;
                engine->Sources = source;
                *output = source;
                result = S_OK;
            }
            else
            {
                delete source;
                result = E_OUTOFMEMORY;
            }
        }
        else if(flags == 2) // XACT_FLAG_SOUNDSOURCE_3D
        {
            result = E_NOTIMPL;
        }
    }
    EmuSwapFS();
    return result;
}

ULONG WINAPI XTL::EmuIXACTSoundSource_AddRef(X_XACTSoundSource* source)
{
    EmuSwapFS();
    ULONG count = 0;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        if(FindSourceLinkLocked(source) && source->ReferenceCount < (std::numeric_limits<ULONG>::max)())
        {
            count = ++source->ReferenceCount;
        }
    }
    EmuSwapFS();
    return count;
}

ULONG WINAPI XTL::EmuIXACTSoundSource_Release(X_XACTSoundSource* source)
{
    EmuSwapFS();
    ULONG count = 0;
    X_XACTSoundCue* released = nullptr;
    X_XACTEngine* releasedEngine = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        if(auto** link = FindSourceLinkLocked(source))
        {
            count = --source->ReferenceCount;
            if(count == 0)
            {
                *link = source->Next;
                StopSourceCuesLocked(source, released);
                ULONG engineCount = 0;
                releasedEngine = ReleaseXactEngineReferenceLocked(source->Engine, &engineCount);
                delete source;
            }
        }
    }
    DestroyXactCueList(released);
    DestroyXactEngine(releasedEngine);
    EmuSwapFS();
    return count;
}

HRESULT WINAPI XTL::EmuIXACTSoundSource_SetPitch(X_XACTSoundSource* source, LONG pitch)
{
    EmuSwapFS();
    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard lock(g_XactEngineMutex);
        if(FindSourceLinkLocked(source) && pitch >= -8192 && pitch <= 8191)
        {
            source->Frequency = cxbx::dsound::PitchToFrequency(pitch);
            result = S_OK;
            for(auto* bank = source->Engine->SoundBanks; bank; bank = bank->Next)
            {
                for(auto* cue = bank->Cues; cue; cue = cue->Next)
                {
                    if(cue->Source == source && FAILED(cue->HostBuffer->SetFrequency(source->Frequency)))
                    {
                        result = E_FAIL;
                    }
                }
            }
        }
    }
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_SetParameterControl(
    X_XACTEngine* engine, const X_XACT_PARAMETER_CONTROL_DESC* controls)
{
    EmuSwapFS();
    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard lock(g_XactEngineMutex);
        if(FindXactEngine(engine) && EmuIsReadableMemoryRange(controls, sizeof(*controls)) &&
           controls->count && controls->count <= SIZE_MAX / sizeof(X_XACT_PARAMETER_ENTRY) &&
           EmuIsReadableMemoryRange(controls->entries, controls->count * sizeof(X_XACT_PARAMETER_ENTRY)))
        {
            // Validate the entire array before updating any live cue.
            result = S_OK;
            for(DWORD i = 0; i < controls->count; ++i)
            {
                const auto& entry = controls->entries[i];
                auto* cue = entry.scope == 1 ? FindXactSoundCue(static_cast<X_XACTSoundCue*>(entry.target)) : nullptr;
                const float end = entry.start + entry.steps * entry.step;
                // Global entries ignore the reserved sound-bank member.
                if(entry.scope > 1 || (entry.scope == 1 &&
                                       (entry.category != 0xff || !cue || cue->SoundBank->Engine != engine)))
                {
                    result = E_INVALIDARG;
                    break;
                }
                if(entry.flags > 1 || !EmuIsReadableMemoryRange(entry.name, 1) ||
                   !(entry.start >= 0 && entry.start <= 1 && entry.step >= -1 && entry.step <= 1 &&
                     end >= 0 && end <= 1))
                {
                    result = E_INVALIDARG;
                    break;
                }
            }
            for(DWORD i = 0; SUCCEEDED(result) && i < controls->count; ++i)
            {
                const auto& entry = controls->entries[i];
                auto* target = entry.scope ? static_cast<X_XACTSoundCue*>(entry.target) : nullptr;
                for(auto* bank = engine->SoundBanks; bank; bank = bank->Next)
                {
                    const auto& curve = bank->Curve;
                    const auto length = std::strlen(curve.name.data()) + 1;
                    if(!curve.count || entry.category != 0xff ||
                       !EmuIsReadableMemoryRange(entry.name, length) ||
                       std::memcmp(entry.name, curve.name.data(), length))
                        continue;
                    if(!target)
                        bank->Parameter.Set(curve, entry.start, entry.step, entry.steps, entry.flags != 0);
                    for(auto* cue = bank->Cues; cue; cue = cue->Next)
                    {
                        if(target && target != cue)
                            continue;
                        cue->Parameter.Set(curve, entry.start, entry.step, entry.steps, entry.flags != 0);
                        if(entry.flags)
                            ApplySourceRouting(cue);
                    }
                }
            }
        }
    }
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundSource_SetMixBins(X_XACTSoundSource* source, const X_DSMIXBINS* bins)
{
    EmuSwapFS();
    HRESULT result = UpdateSourceRouting(source, bins, false);
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundSource_SetMixBinVolumes(X_XACTSoundSource* source, const X_DSMIXBINS* bins)
{
    EmuSwapFS();
    HRESULT result = UpdateSourceRouting(source, bins, true);
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundSource_StopSoundCues(X_XACTSoundSource* source)
{
    EmuSwapFS();
    HRESULT result = E_INVALIDARG;
    X_XACTSoundCue* released = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        if(FindSourceLinkLocked(source))
        {
            StopSourceCuesLocked(source, released);
            result = S_OK;
        }
    }
    DestroyXactCueList(released);
    EmuSwapFS();
    return result;
}

static HRESULT RegisterWaveBank(XTL::X_XACTEngine* owner, const BYTE* data, DWORD size,
                                const XTL::X_XACTStreamingParameters* stream, XTL::X_XACTWaveBank** output)
{
    if(!output)
        return E_POINTER;
    *output = nullptr;

    std::unique_ptr<XTL::X_XACTWaveBank> bank(new(std::nothrow) XTL::X_XACTWaveBank{});
    if(!bank)
        return E_OUTOFMEMORY;

    // File-backed banks use the same cue decoder. Only the pages touched
    // by the metadata and the selected wave need to be resident.
    if(stream)
    {
        if(!EmuIsReadableMemoryRange(stream, sizeof(*stream)) || !bank->File.Open(stream->file, stream->offset))
            return E_INVALIDARG;
        data = bank->File.Data();
        size = bank->File.Size();
    }
    else if(!EmuIsReadableMemoryRange(data, size))
        return E_INVALIDARG;

    if(!IsWaveBankValid(data, size, stream != nullptr))
        return E_INVALIDARG;

    const std::lock_guard lock(g_XactEngineMutex);
    auto* engine = FindXactEngine(owner);
    if(!engine || !AddXactEngineReferenceLocked(engine))
        return E_INVALIDARG;
    bank->Engine = engine;
    bank->Data = data;
    bank->Size = size;
    bank->Next = engine->WaveBanks;
    engine->WaveBanks = bank.release();
    *output = engine->WaveBanks;
    return S_OK;
}

HRESULT WINAPI XTL::EmuIXACTEngine_RegisterWaveBank(
    X_XACTEngine* engine, PVOID data, DWORD size, X_XACTWaveBank** output)
{
    EmuSwapFS();
    const HRESULT result = RegisterWaveBank(engine, static_cast<const BYTE*>(data), size, nullptr, output);
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_RegisterStreamedWaveBank(
    X_XACTEngine* engine, const X_XACTStreamingParameters* parameters, X_XACTWaveBank** output)
{
    EmuSwapFS();
    const HRESULT result = RegisterWaveBank(engine, nullptr, 0, parameters, output);
    EmuSwapFS();
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_UnRegisterWaveBank(
    X_XACTEngine* pEngine,
    X_XACTWaveBank* pWaveBank)
{
    EmuSwapFS(); // Win2k/XP FS

    X_XACTWaveBank* releasedWaveBank = nullptr;
    X_XACTEngine* releasedEngine = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            X_XACTWaveBank** link = &engine->WaveBanks;
            while(*link != nullptr && *link != pWaveBank)
            {
                link = &(*link)->Next;
            }
            if(*link != nullptr)
            {
                releasedWaveBank = *link;
                *link = releasedWaveBank->Next;
                ULONG referenceCount = 0;
                releasedEngine = ReleaseXactEngineReferenceLocked(
                    engine, &referenceCount);
            }
        }
    }

    const bool found = releasedWaveBank != nullptr;
    delete releasedWaveBank;
    DestroyXactEngine(releasedEngine);
    EmuSwapFS(); // Xbox FS
    return found ? S_OK : E_INVALIDARG;
}

HRESULT WINAPI XTL::EmuIXACTEngine_CreateSoundBank(
    X_XACTEngine* pEngine,
    PVOID pvData,
    DWORD dwSize,
    X_XACTSoundBank** ppSoundBank)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ppSoundBank == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_POINTER;
    }
    *ppSoundBank = nullptr;

    const BYTE* data = static_cast<const BYTE*>(pvData);
    DWORD soundBankSize = 0;
    if(!EmuIsReadableMemoryRange(data, dwSize) || !GetSoundBankSize(data, dwSize, &soundBankSize))
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }

    X_XACTSoundBank* soundBank = new(std::nothrow) X_XACTSoundBank{};
    if(soundBank == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_OUTOFMEMORY;
    }

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr && AddXactEngineReferenceLocked(engine))
        {
            soundBank->Engine = engine;
            soundBank->Data = data;
            soundBank->Curve = cxbx::audio::XactVolumeCurve::Parse({ data, dwSize });
            soundBank->Size = soundBankSize;
            soundBank->ReferenceCount = 1;
            soundBank->Next = engine->SoundBanks;
            engine->SoundBanks = soundBank;
            *ppSoundBank = soundBank;
            result = S_OK;
        }
    }

    if(FAILED(result))
    {
        delete soundBank;
    }
    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_RegisterNotification(
    X_XACTEngine* pEngine,
    const X_XACT_NOTIFICATION_DESCRIPTION* pNotificationDesc)
{
    EmuSwapFS(); // Win2k/XP FS

    if(pNotificationDesc == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }
    if(pNotificationDesc->wType != XactNotificationStop ||
       (pNotificationDesc->wFlags & XactNotificationUseWaveBankFlag) != 0 ||
       (pNotificationDesc->wFlags &
        ~(XactNotificationPersistentFlag | XactNotificationFilterMask)) != 0 ||
       pNotificationDesc->hEvent != nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_NOTIMPL;
    }

    XactNotificationRegistration* registration =
        new(std::nothrow) XactNotificationRegistration{};
    if(registration == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_OUTOFMEMORY;
    }
    registration->Description = *pNotificationDesc;

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        bool valid = engine != nullptr;
        if(valid &&
           (pNotificationDesc->wFlags &
            XactNotificationUseSoundCueIndexFlag) != 0)
        {
            X_XACTSoundBank* soundBank =
                FindXactSoundBank(pNotificationDesc->u.pSoundBank);
            WORD cueCount = 0;
            valid = soundBank != nullptr && soundBank->Engine == engine &&
                    ReadXactWord(
                        soundBank->Data,
                        soundBank->Size,
                        0x1E,
                        &cueCount) &&
                    pNotificationDesc->dwSoundCueIndex < cueCount;
        }
        if(valid &&
           (pNotificationDesc->wFlags &
            XactNotificationUseSoundCueInstanceFlag) != 0)
        {
            X_XACTSoundCue* cue =
                FindXactSoundCue(pNotificationDesc->pSoundCue);
            valid = cue != nullptr && cue->SoundBank->Engine == engine;
        }
        if(valid)
        {
            registration->Next = engine->NotificationRegistrations;
            engine->NotificationRegistrations = registration;
            registration = nullptr;
            result = S_OK;
        }
    }

    delete registration;
    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_UnRegisterNotification(
    X_XACTEngine* pEngine,
    const X_XACT_NOTIFICATION_DESCRIPTION* pNotificationDesc)
{
    EmuSwapFS(); // Win2k/XP FS

    if(pNotificationDesc == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            result = E_FAIL;
            XactNotificationRegistration** link =
                &engine->NotificationRegistrations;
            while(*link != nullptr)
            {
                XactNotificationRegistration* registration = *link;
                if(IsNotificationDescriptionEqual(
                       registration->Description,
                       *pNotificationDesc))
                {
                    *link = registration->Next;
                    delete registration;
                    result = S_OK;
                    break;
                }
                link = &registration->Next;
            }
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_GetNotification(
    X_XACTEngine* pEngine,
    const X_XACT_NOTIFICATION_DESCRIPTION* pNotificationDesc,
    X_XACT_NOTIFICATION* pNotification)
{
    EmuSwapFS(); // Win2k/XP FS

    if(pNotification == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_POINTER;
    }
    *pNotification = {};

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            result = S_FALSE;
            XactQueuedNotification** link = &engine->NotificationHead;
            while(*link != nullptr)
            {
                if(DoesNotificationMatchDescription(
                       (*link)->Notification, pNotificationDesc))
                {
                    *pNotification = (*link)->Notification;
                    RemoveQueuedNotificationLocked(engine, link);
                    result = S_OK;
                    break;
                }
                link = &(*link)->Next;
            }
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTEngine_FlushNotification(
    X_XACTEngine* pEngine,
    const X_XACT_NOTIFICATION_DESCRIPTION* pNotificationDesc)
{
    EmuSwapFS(); // Win2k/XP FS

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTEngine* engine = FindXactEngine(pEngine);
        if(engine != nullptr)
        {
            XactQueuedNotification** link = &engine->NotificationHead;
            while(*link != nullptr)
            {
                if(DoesNotificationMatchDescription(
                       (*link)->Notification, pNotificationDesc))
                {
                    RemoveQueuedNotificationLocked(engine, link);
                }
                else
                {
                    link = &(*link)->Next;
                }
            }
            result = S_OK;
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

ULONG WINAPI XTL::EmuIXACTSoundBank_AddRef(X_XACTSoundBank* pSoundBank)
{
    EmuSwapFS(); // Win2k/XP FS

    ULONG referenceCount = 0;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        if(soundBank != nullptr)
        {
            if(soundBank->ReferenceCount <
               (std::numeric_limits<ULONG>::max)())
            {
                ++soundBank->ReferenceCount;
            }
            referenceCount = soundBank->ReferenceCount;
        }
    }

    EmuSwapFS(); // Xbox FS
    return referenceCount;
}

ULONG WINAPI XTL::EmuIXACTSoundBank_Release(X_XACTSoundBank* pSoundBank)
{
    EmuSwapFS(); // Win2k/XP FS

    ULONG referenceCount = 0;
    X_XACTSoundBank* releasedSoundBank = nullptr;
    X_XACTSoundCue* releasedCues = nullptr;
    X_XACTEngine* releasedEngine = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        if(soundBank != nullptr)
        {
            if(soundBank->ReferenceCount > 1)
            {
                referenceCount = --soundBank->ReferenceCount;
            }
            else
            {
                X_XACTEngine* engine = soundBank->Engine;
                X_XACTSoundBank** link = &engine->SoundBanks;
                while(*link != nullptr && *link != soundBank)
                {
                    link = &(*link)->Next;
                }
                if(*link != nullptr)
                {
                    *link = soundBank->Next;
                    RemoveSoundBankNotificationsLocked(engine, soundBank);
                    releasedCues = soundBank->Cues;
                    soundBank->Cues = nullptr;
                    releasedSoundBank = soundBank;
                    ULONG engineReferenceCount = 0;
                    releasedEngine = ReleaseXactEngineReferenceLocked(
                        engine, &engineReferenceCount);
                }
            }
        }
    }

    DestroyXactCueList(releasedCues);
    delete releasedSoundBank;
    DestroyXactEngine(releasedEngine);
    EmuSwapFS(); // Xbox FS
    return referenceCount;
}

HRESULT WINAPI XTL::EmuIXACTSoundBank_GetSoundCueIndexFromFriendlyName(
    X_XACTSoundBank* pSoundBank,
    PCSTR pFriendlyName,
    PDWORD pdwSoundCueIndex)
{
    EmuSwapFS(); // Win2k/XP FS

    if(pdwSoundCueIndex == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_POINTER;
    }
    *pdwSoundCueIndex = XactSoundBankInvalidCueIndex;
    if(pFriendlyName == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }

    HRESULT result = E_FAIL;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        DWORD soundBankSize = 0;
        DWORD flags = 0;
        WORD cueCount = 0;
        if(soundBank != nullptr &&
           GetSoundBankSize(
               soundBank->Data, soundBank->Size, &soundBankSize) &&
           ReadXactDword(soundBank->Data, soundBankSize, 0x18, &flags) &&
           ReadXactWord(soundBank->Data, soundBankSize, 0x1E, &cueCount) &&
           (flags & XactSoundBankNamesUnavailableFlag) == 0)
        {
            for(DWORD index = 0; index < cueCount; ++index)
            {
                DWORD nameOffset = 0;
                const DWORD cueOffset = XactSoundBankHeaderSize +
                                        index * XactSoundBankCueEntrySize;
                if(ReadXactDword(
                       soundBank->Data,
                       soundBankSize,
                       cueOffset,
                       &nameOffset) &&
                   std::strcmp(
                       reinterpret_cast<const char*>(
                           soundBank->Data + nameOffset),
                       pFriendlyName) == 0)
                {
                    *pdwSoundCueIndex = index;
                    result = S_OK;
                    break;
                }
            }
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundBank_PrepareEx(
    X_XACTSoundBank* pSoundBank,
    const X_XACT_PREPARE_SOUNDCUE* pPrepareData,
    X_XACTSoundCue** ppSoundCue)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ppSoundCue == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_POINTER;
    }
    *ppSoundCue = nullptr;
    if(pPrepareData == nullptr)
    {
        EmuSwapFS(); // Xbox FS
        return E_INVALIDARG;
    }

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        if(soundBank != nullptr)
        {
            result = CreateXactCueLocked(
                soundBank, pPrepareData, false, ppSoundCue);
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundBank_PlayEx(
    X_XACTSoundBank* pSoundBank,
    const X_XACT_PREPARE_SOUNDCUE* pPrepareData,
    X_XACTSoundCue** ppSoundCue)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ppSoundCue != nullptr)
    {
        *ppSoundCue = nullptr;
    }
    if(pPrepareData == nullptr ||
       (ppSoundCue == nullptr &&
        (pPrepareData->dwFlags & XactSoundCueAutoReleaseFlag) == 0))
    {
        EmuSwapFS(); // Xbox FS
        return pPrepareData == nullptr ? E_INVALIDARG : E_POINTER;
    }

    HRESULT result = E_INVALIDARG;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        if(soundBank != nullptr)
        {
            result = CreateXactCueLocked(
                soundBank, pPrepareData, true, ppSoundCue);
        }
    }

    EmuSwapFS(); // Xbox FS
    return result;
}

HRESULT WINAPI XTL::EmuIXACTSoundBank_Stop(
    X_XACTSoundBank* pSoundBank,
    DWORD dwSoundCueIndex,
    DWORD dwFlags,
    X_XACTSoundCue* pSoundCue)
{
    EmuSwapFS(); // Win2k/XP FS
    (void)dwFlags;

    HRESULT result = E_INVALIDARG;
    X_XACTSoundCue* releasedCues = nullptr;
    {
        const std::lock_guard<std::mutex> lock(g_XactEngineMutex);
        X_XACTSoundBank* soundBank = FindXactSoundBank(pSoundBank);
        if(soundBank != nullptr)
        {
            result = S_OK;
            X_XACTSoundCue** link = &soundBank->Cues;
            while(*link != nullptr)
            {
                X_XACTSoundCue* cue = *link;
                const bool matches = pSoundCue != nullptr
                                         ? cue == pSoundCue
                                         : dwSoundCueIndex ==
                                                   XactSoundBankInvalidCueIndex ||
                                               cue->CueIndex ==
                                                   dwSoundCueIndex;
                if(matches)
                {
                    cue->Playing = false;
                    QueueStopNotificationsLocked(cue, true);
                    *link = cue->Next;
                    cue->Next = releasedCues;
                    releasedCues = cue;
                    if(pSoundCue != nullptr)
                    {
                        break;
                    }
                }
                else
                {
                    link = &cue->Next;
                }
            }
            if(pSoundCue != nullptr && releasedCues == nullptr)
            {
                result = E_INVALIDARG;
            }
        }
    }

    DestroyXactCueList(releasedCues);
    EmuSwapFS(); // Xbox FS
    return result;
}
