#pragma once

#include "dsound_voice.h"
#include <cstdint>
#include <mutex>

namespace XTL
{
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
struct X_DSoundStreamState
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
    std::mutex Lock;
    X_DSoundStreamState* Next;
};

} // namespace XTL

namespace cxbx::dsound
{
inline constexpr WORD kWaveFormatXboxAdpcm = 0x0069;
HRESULT StartStreamPlaybackLocked(XTL::X_DSoundStreamState* state);
void StopPolling(XTL::X_DSoundStreamState* state);
void ResetStoppedStream(XTL::X_DSoundStreamState* state);
void PumpStream(XTL::X_DSoundStreamState* state);
void FlushStream(XTL::X_DSoundStreamState* state, bool invokeCallbacks);
HRESULT SubmitStreamPacket(XTL::X_DSoundStreamState* state, const XTL::X_XMEDIAPACKET* packet);
} // namespace cxbx::dsound
