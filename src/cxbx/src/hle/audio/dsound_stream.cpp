#define _XBOXKRNL_LOCAL_
#include "dsound_stream.h"
#include "../kernel/object_handles.h"
#include "fs_emulation.h"
#include "core/audio_poller.h"
#include "core/pcm_converter.h"
#include "core/xbox_adpcm_decoder.h"
#include "core/trace.h"
#include <cstring>

namespace cxbx::dsound
{
using XTL::StreamPacket;
constexpr DWORD kXMediaPacketStatusPending = static_cast<DWORD>(E_PENDING);
constexpr DWORD kXMediaPacketStatusSuccess = static_cast<DWORD>(S_OK);
constexpr DWORD kXMediaPacketStatusFlushed = static_cast<DWORD>(E_ABORT);
constexpr DWORD kXMediaPacketStatusFailure = static_cast<DWORD>(E_FAIL);

namespace
{
void PumpLocked(XTL::X_DSoundStreamState* state, std::unique_lock<std::mutex>& lock);

bool PollStreamPackets(XTL::X_DSoundStreamState& state)
{
    // Do not wait behind a producer while pinning the polling list. Only
    // streams without guest callbacks run here, so no guest FS is needed.
    std::unique_lock lock(state.Lock, std::try_to_lock);
    if(!lock)
    {
        return true;
    }
    if(state.Playing && !state.Paused)
    {
        PumpLocked(&state, lock);
    }
    return state.Playing && !state.Paused;
}

audio::AudioPoller<XTL::X_DSoundStreamState> g_StreamPoller(std::chrono::milliseconds(5), PollStreamPackets);
} // namespace

void StopPolling(XTL::X_DSoundStreamState* state)
{
    // The final reference has left the stream registry. Drain any active
    // pass before flushing packets or destroying the host buffer.
    if(!state->Callback)
    {
        g_StreamPoller.Remove(*state);
    }
}

HRESULT StartStreamPlaybackLocked(XTL::X_DSoundStreamState* state)
{
    if(state->PacketCount == 0)
    {
        return DS_OK;
    }

    // A producer can wait exclusively on status words or events. Only those
    // streams can use a host worker. Guest callbacks require a guest FS.
    if(!state->Callback && !g_StreamPoller.Add(*state))
    {
        return E_OUTOFMEMORY;
    }

    DWORD playCursor = 0;
    DWORD writeCursor = 0;
    state->HostBuffer->GetCurrentPosition(&playCursor, &writeCursor);
    state->LastPlayCursor = playCursor;

    const HRESULT result = state->HostBuffer->Play(0, 0, DSBPLAY_LOOPING);
    state->Playing = SUCCEEDED(result);
    return result;
}

static void ClearStreamBuffer(XTL::X_DSoundStreamState* state)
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

static void TraceStreamFinish(const XTL::X_DSoundStreamState* state,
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
static void FinishStreamPacketLocked(std::unique_lock<std::mutex>& lock,
                                     XTL::X_DSoundStreamState* state, const StreamPacket& packet,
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

    using trace::DeliveryPath;
    const auto delivery = [stream = state->TraceGeneration, id = packet.TraceId](DeliveryPath path, std::uint32_t resource = 0)
    {
        if(trace::IsEnabled(trace::Channel::Audio))
        {
            trace::RecordDetail(trace::Event::AudioDelivery, stream, id, static_cast<std::uint32_t>(path), resource);
        }
    };
    if(state->Callback != NULL && invokeCallbacks)
    {
        delivery(DeliveryPath::CallbackBegin);
        lock.unlock();
        EmuSwapFS();
        state->Callback(state->CallbackContext, packet.Context, status);
        EmuSwapFS();
        delivery(DeliveryPath::CallbackReturn);
        lock.lock();
    }
    else if(packet.CompletionEvent != NULL)
    {
        std::uint32_t identity = 0;
        const bool sent = EmuSignalGuestEvent(packet.CompletionEvent, &identity);
        delivery(sent ? DeliveryPath::EventSet : DeliveryPath::EventFailed, identity);
    }
    else
    {
        delivery(DeliveryPath::NoTarget);
    }
}

void ResetStoppedStream(XTL::X_DSoundStreamState* state)
{
    state->HostBuffer->Stop();
    state->HostBuffer->SetCurrentPosition(0);
    state->LastPlayCursor = 0;
    state->PlayedBytes = 0;
    state->WrittenBytes = 0;
    state->Playing = false;
    ClearStreamBuffer(state);
}

namespace
{
void PumpLocked(XTL::X_DSoundStreamState* state, std::unique_lock<std::mutex>& lock)
{
    for(;;)
    {
        StreamPacket completed = {};
        bool hasCompletion = false;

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
            FinishStreamPacketLocked(lock, state, completed, kXMediaPacketStatusSuccess, true);
        }
        if(!hasCompletion)
        {
            break;
        }
    }
}

} // namespace

void PumpStream(XTL::X_DSoundStreamState* state)
{
    std::unique_lock lock(state->Lock);
    PumpLocked(state, lock);
}

void FlushStream(XTL::X_DSoundStreamState* state, bool invokeCallbacks)
{
    std::unique_lock lock(state->Lock);
    while(state->PacketCount != 0)
    {
        const StreamPacket flushed = state->Packets[state->PacketHead];
        state->PacketHead = (state->PacketHead + 1) % state->PacketCapacity;
        state->PacketCount--;
        FinishStreamPacketLocked(lock, state, flushed, kXMediaPacketStatusFlushed, invokeCallbacks);
    }
    ResetStoppedStream(state);
    state->Paused = false;
    state->Synchronized = false;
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

HRESULT SubmitStreamPacket(XTL::X_DSoundStreamState* state, const XTL::X_XMEDIAPACKET* pInputBuffer)
{
    const std::lock_guard lock(state->Lock);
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

    return hRet;
}
} // namespace cxbx::dsound
