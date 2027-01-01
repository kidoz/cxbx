// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->dsound_emulation.h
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
#ifndef EMUDSOUND_H
#define EMUDSOUND_H

#include "core/xbe.h"

#undef FIELD_OFFSET // prevent macro redefinition warnings
#include <windows.h>

#include <dsound.h>

// ******************************************************************
// * X_CDirectSound
// ******************************************************************
struct X_CDirectSound
{
    // TODO: Fill this in?
};

// ******************************************************************
// * Xbox mix-bin assignment (DSound.h; the host dsound.h has none of it)
// ******************************************************************
#define X_DSMIXBIN_ASSIGNMENT_MAX 8

// DSMIXBIN_* destinations that name a speaker, the 3D cross-talk set or the
// I3DL2 reverb path. DSMIXBIN_FXSEND_* and DSMIXBIN_VOICE_* follow them.
enum X_DSMIXBIN : DWORD
{
    X_DSMIXBIN_FRONT_LEFT = 0,
    X_DSMIXBIN_FRONT_RIGHT = 1,
    X_DSMIXBIN_FRONT_CENTER = 2,
    X_DSMIXBIN_LOW_FREQUENCY = 3,
    X_DSMIXBIN_BACK_LEFT = 4,
    X_DSMIXBIN_BACK_RIGHT = 5,
    X_DSMIXBIN_XTLK_FRONT_LEFT = 6,
    X_DSMIXBIN_XTLK_FRONT_RIGHT = 7,
    X_DSMIXBIN_XTLK_BACK_LEFT = 8,
    X_DSMIXBIN_XTLK_BACK_RIGHT = 9,
    X_DSMIXBIN_I3DL2 = 10,

    // The mixbin a DSBCAPS_MIXIN buffer reads the voices routed into it from.
    X_DSMIXBIN_SUBMIX = 31,

    // Every documented destination fits; a mixbin beyond them has no slot.
    X_DSMIXBIN_COUNT = 32
};

struct X_DSMIXBINVOLUMEPAIR
{
    DWORD dwMixBin;
    LONG lVolume;
};

struct X_DSMIXBINS
{
    DWORD dwMixBinCount;
    X_DSMIXBINVOLUMEPAIR* lpMixBinVolumePairs;
};

static_assert(sizeof(X_DSMIXBINVOLUMEPAIR) == 0x08, "Xbox DSMIXBINVOLUMEPAIR ABI size changed");
static_assert(sizeof(X_DSMIXBINS) == 0x08, "Xbox DSMIXBINS ABI size changed");

struct X_DSVOICEPROPS
{
    DWORD dwMixBinCount;
    X_DSMIXBINVOLUMEPAIR MixBinVolumePairs[X_DSMIXBIN_ASSIGNMENT_MAX];
    LONG lPitch;
    LONG l3DDistanceVolume;
    LONG l3DConeVolume;
    LONG l3DDopplerPitch;
    LONG lI3DL2DirectVolume;
    LONG lI3DL2RoomVolume;
};

static_assert(sizeof(X_DSVOICEPROPS) == 0x5C, "Xbox DSVOICEPROPS ABI size changed");

// A voice's settings the way CDirectSoundVoiceSettings keeps them: the
// assigned mixbins in order, the volume of each mixbin, the voice volume,
// headroom and pitch, and the mix-in buffer it plays into. GetVoiceProperties
// reports them and the host buffer plays by them. Host-only state.
//
// This legacy header is included inside namespace XTL, while the voice model
// lives in the global namespace. Leave and re-enter XTL around the model
// include so a translation unit that includes this header first still compiles.
} // namespace XTL
#include "core/dsound_voice_model.h"
#include <memory>
namespace XTL
{
using X_DSMixBinState = ::cxbx::audio::VoiceSettings;

// ******************************************************************
// * X_CDirectSoundBuffer
// ******************************************************************
struct X_CDirectSoundBuffer;
struct BufferNotifications;
class X_CDirectSoundStream;

// Host-only: the link that keeps a voice on the list of the mix-in buffer it
// plays into, so that a change to the buffer reaches the voices it plays.
// Exactly one of the two voices is set.
struct X_DSRoutedVoice
{
    X_DSRoutedVoice* Next;
    X_CDirectSoundBuffer* Buffer;
    X_CDirectSoundStream* Stream;
};

// Host-side state for the legacy 3D setters. A listener move may need
// to recalculate an active source while its next position is deferred.
struct X_DSBuffer3D
{
    ::cxbx::audio::Vector3 position{};
    float minimum = 1.0f;
    float maximum = 1.0e9f;
    float rolloff = 1.0f;
};

struct X_CDirectSoundBuffer
{
    BYTE UnknownA[0x20]; // Offset: 0x00

    IDirectSoundBuffer* EmuDirectSoundBuffer8; // Offset: 0x20

    BYTE UnknownB[0x0C]; // Offset: 0x24

    // The title believes this is a full guest CDirectSoundBuffer, which is
    // considerably larger than the fields above; un-hooked inline guest code
    // that stores into later fields must land in memory we own, not in the
    // next heap block.
    BYTE EmuGuardTail[0x200];

    // Host-only state used when Xbox SetBufferData replaces the storage of a
    // static buffer. Keep it after the guest-visible guard area so unhooked
    // guest code cannot overwrite it through a CDirectSoundBuffer offset.
    // MCPX state retained even when the host mixer cannot apply these effects.
    DWORD EmuEnvelope[2][10] = {};
    DWORD EmuFilter[6] = {};
    DWORD EmuLfo[2][6] = {};
    DWORD EmuPausedStatus = 0;
    bool EmuSynchPlayback = false;
    DWORD EmuBufferFlags;
    DWORD EmuBufferBytes;
    DWORD EmuWaveFormatBytes;
    BYTE EmuWaveFormat[64];
    DWORD EmuGuestBufferBytes;
    // SetBufferData binds guest-owned memory. A voice can subsequently
    // choose a PCM format and a byte range within this bank.
    const BYTE* EmuPcmBank = nullptr;
    DWORD EmuPcmBankBytes = 0;
    DWORD EmuPcmPlayStart = 0;
    DWORD EmuPcmRefreshOffset = MAXDWORD;
    // Encoded byte range represented by the host PCM voice. Lock still
    // addresses the entire guest bank.
    DWORD EmuXboxAdpcmPlayStart;
    DWORD EmuXboxAdpcmPlayBytes;
    // A non-owning SetBufferData binding. The decoder owns its separate copy.
    BYTE* EmuGuestAdpcmBank = nullptr;
    BYTE* EmuXboxAdpcmBuffer;
    BYTE* EmuXboxAdpcmDecodedBuffer;
    BOOL EmuXboxAdpcmDirty;
    BOOL EmuXboxAdpcmRegistered;
    X_CDirectSoundBuffer* EmuXboxAdpcmNext;
    X_DSMixBinState EmuMixBins;
    X_DSBuffer3D EmuSource{};
    X_DSBuffer3D EmuPendingSource{};
    bool EmuSourceActive = false;
    bool EmuSourceDirty = false;

    // The voices routed into this buffer with SetOutputBuffer, and this
    // buffer's own link when it is routed into another one.
    X_DSRoutedVoice* EmuSources = NULL;
    X_DSRoutedVoice EmuRoute = {};

    // Host-only registry link: identifies HLE-created buffers when a guest
    // passes a pointer to an audio entry point.
    X_CDirectSoundBuffer* EmuRegistryNext = NULL;
    std::unique_ptr<BufferNotifications> EmuNotifications;
};

static_assert(offsetof(X_CDirectSoundBuffer, EmuDirectSoundBuffer8) == 0x20);

// ******************************************************************
// * X_CDirectSoundStream
// ******************************************************************
struct X_DSoundStreamState;

struct X_XMEDIAPACKET
{
    LPVOID pvBuffer;
    DWORD dwMaxSize;
    LPDWORD pdwCompletedSize;
    LPDWORD pdwStatus;
    union
    {
        HANDLE hCompletionEvent;
        LPVOID pContext;
    };
    LONGLONG* prtTimestamp;
};

struct X_XMEDIAINFO
{
    DWORD dwFlags;
    DWORD dwInputSize;
    DWORD dwOutputSize;
    DWORD dwMaxLookahead;
};

typedef VOID(CALLBACK* X_LPFNXMEDIAOBJECTCALLBACK)(LPVOID pStreamContext, LPVOID pPacketContext, DWORD dwStatus);

class X_CDirectSoundStream
{
  public:
    // ******************************************************************
    // * Construct VTable (or grab ptr to existing)
    // ******************************************************************
    X_CDirectSoundStream() : pVtbl(&vtbl), EmuState(NULL), EmuRefCount(1), EmuMixBins() {};

    // ******************************************************************
    // * VTable (cached by each instance, via constructor)
    // ******************************************************************
    struct _vtbl
    {
        ULONG(WINAPI* AddRef)(X_CDirectSoundStream* pThis);                         // 0x00
        ULONG(WINAPI* Release)(X_CDirectSoundStream* pThis);                        // 0x04
        HRESULT(WINAPI* GetInfo)(X_CDirectSoundStream* pThis, X_XMEDIAINFO* pInfo); // 0x08
        HRESULT(WINAPI* GetStatus)(X_CDirectSoundStream* pThis, LPDWORD pdwStatus); // 0x0C
        HRESULT(WINAPI* Process)                                                    // 0x10
        (
            X_CDirectSoundStream* pThis,
            const X_XMEDIAPACKET* pInputBuffer,
            const X_XMEDIAPACKET* pOutputBuffer);
        HRESULT(WINAPI* Discontinuity)(X_CDirectSoundStream* pThis); // 0x14
        HRESULT(WINAPI* Flush)(X_CDirectSoundStream* pThis);         // 0x18
    }* pVtbl;

    // Host-only state. Guest addresses and host DirectSound objects never
    // share a representation.
    X_DSoundStreamState* EmuState;
    LONG EmuRefCount; // Accessed through std::atomic_ref after publication.

    // ******************************************************************
    // * Global Vtbl for this class
    // ******************************************************************
    static _vtbl vtbl;

    // ******************************************************************
    // * Debug Mode guard for detecting naughty data accesses
    // ******************************************************************
    BYTE EmuGuardTail[0x200];

    // Host-only, behind the guard area: what GetVoiceProperties reports, and
    // the stream's link on the list of the mix-in buffer it plays into.
    X_DSMixBinState EmuMixBins;
    DWORD EmuEnvelope[2][10] = {};
    DWORD EmuFilter[6] = {};
    DWORD EmuLfo[2][6] = {};
    X_DSRoutedVoice EmuRoute = {};
};

static_assert(sizeof(X_XMEDIAPACKET) == 0x18, "Xbox XMEDIAPACKET ABI size changed");
static_assert(offsetof(X_XMEDIAPACKET, prtTimestamp) == 0x14, "Xbox XMEDIAPACKET ABI layout changed");
static_assert(offsetof(X_CDirectSoundStream, pVtbl) == 0x00, "Xbox stream vtable must remain first");

// ******************************************************************
// * X_DSBUFFERDESC
// ******************************************************************
struct X_DSBUFFERDESC
{
    DWORD dwSize;
    DWORD dwFlags;
    DWORD dwBufferBytes;
    LPWAVEFORMATEX lpwfxFormat;
    const X_DSMIXBINS* lpMixBins;
    DWORD dwInputMixBin;
};

// ******************************************************************
// * X_DSSTREAMDESC
// ******************************************************************
struct X_DSSTREAMDESC
{
    DWORD dwFlags;
    DWORD dwMaxAttachedPackets;
    LPWAVEFORMATEX lpwfxFormat;
    X_LPFNXMEDIAOBJECTCALLBACK lpfnCallback;
    LPVOID lpvContext;
    const X_DSMIXBINS* lpMixBins;
};

static_assert(sizeof(X_DSSTREAMDESC) == 0x18, "Xbox DSSTREAMDESC ABI size changed");

// ******************************************************************
// * func: EmuDirectSoundCreate
// ******************************************************************
HRESULT WINAPI EmuDirectSoundCreate(
    LPVOID pguidDeviceId,
    LPDIRECTSOUND8* ppDirectSound,
    LPUNKNOWN pUnknown);

// ******************************************************************
// * func: EmuDirectSoundCreateBuffer
// ******************************************************************
HRESULT WINAPI EmuDirectSoundCreateBuffer(
    X_DSBUFFERDESC* pdsbd,
    X_CDirectSoundBuffer** ppBuffer);

// ******************************************************************
// * func: EmuDirectSoundCreateStream
// ******************************************************************
HRESULT WINAPI EmuDirectSoundCreateStream(
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream);

// ******************************************************************
// * func: EmuIDirectSound8_CreateStream
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_CreateStream(
    LPDIRECTSOUND8 pThis,
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream,
    PVOID pUnknown);

// ******************************************************************
// * func: EmuIDirectSound8_CreateBuffer
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_CreateBuffer(
    LPDIRECTSOUND8 pThis,
    X_DSBUFFERDESC* pdssd,
    X_CDirectSoundBuffer** ppBuffer,
    PVOID pUnknown);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetVolume
// ******************************************************************
ULONG WINAPI EmuCDirectSoundStream_SetVolume(X_CDirectSoundStream* pThis, LONG lVolume);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetRolloffFactor
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetRolloffFactor(
    X_CDirectSoundStream* pThis,
    FLOAT fRolloffFactor,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_AddRef
// ******************************************************************
ULONG WINAPI EmuCDirectSoundStream_AddRef(X_CDirectSoundStream* pThis);

// ******************************************************************
// * func: EmuCDirectSoundStream_Release
// ******************************************************************
ULONG WINAPI EmuCDirectSoundStream_Release(X_CDirectSoundStream* pThis);

// ******************************************************************
// * func: EmuCDirectSoundStream_Process
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_Process(
    X_CDirectSoundStream* pThis,
    const X_XMEDIAPACKET* pInputBuffer,
    const X_XMEDIAPACKET* pOutputBuffer);

HRESULT WINAPI EmuCDirectSoundStream_GetInfo(
    X_CDirectSoundStream* pThis,
    X_XMEDIAINFO* pInfo);

HRESULT WINAPI EmuCDirectSoundStream_GetStatus(
    X_CDirectSoundStream* pThis,
    LPDWORD pdwStatus);

// ******************************************************************
// * func: EmuCDirectSoundStream_Discontinuity
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_Discontinuity(X_CDirectSoundStream* pThis);

// ******************************************************************
// * func: EmuCDirectSoundStream_Pause
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_Pause(
    PVOID pStream,
    DWORD dwPause);

// ******************************************************************
// * func: EmuIDirectSound8_AddRef
// ******************************************************************
ULONG WINAPI EmuIDirectSound8_AddRef(
    LPDIRECTSOUND8 pThis);

// ******************************************************************
// * func: EmuIDirectSound8_Release
// ******************************************************************
ULONG WINAPI EmuIDirectSound8_Release(
    LPDIRECTSOUND8 pThis);

// ******************************************************************
// * func: EmuIDirectSound8_SynchPlayback
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SynchPlayback(
    LPDIRECTSOUND8 pThis);

// ******************************************************************
// * func: EmuIDirectSound8_GetOutputLevels
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_GetOutputLevels(
    LPDIRECTSOUND8 pThis,
    PVOID pOutputLevels,
    BOOL fResetPeakValues);

// ******************************************************************
// * func: EmuIDirectSound8_DownloadEffectsImage
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_DownloadEffectsImage(
    LPDIRECTSOUND8 pThis,
    LPCVOID pvImageBuffer,
    DWORD dwImageSize,
    PVOID pImageLoc,
    PVOID* ppImageDesc
);

HRESULT WINAPI EmuIDirectSound8_EnableHeadphones(LPDIRECTSOUND8 device, BOOL enabled);
HRESULT WINAPI EmuIDirectSound8_CommitEffectData(LPDIRECTSOUND8 device);
HRESULT WINAPI EmuIDirectSound8_GetEffectData(
    LPDIRECTSOUND8 device, DWORD effectIndex, DWORD offset, LPVOID data, DWORD size);

HRESULT WINAPI EmuIDirectSound8_SetEffectData(
    LPDIRECTSOUND8 device, DWORD effectIndex, DWORD offset, LPCVOID data, DWORD size, DWORD apply);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetHeadroom
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetHeadroom(
    PVOID pThis,
    DWORD dwHeadroom);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetAllParameters
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetAllParameters(
    PVOID pThis,
    PVOID pUnknown,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeAngles
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetConeAngles(
    PVOID pThis,
    DWORD dwInsideConeAngle,
    DWORD dwOutsideConeAngle,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeOutsideVolume
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetConeOutsideVolume(
    PVOID pThis,
    LONG lConeOutsideVolume,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetMaxDistance
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetMaxDistance(
    PVOID pThis,
    D3DVALUE fMaxDistance,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetMinDistance
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetMinDistance(
    PVOID pThis,
    D3DVALUE fMinDistance,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetVelocity
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetVelocity(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetConeOrientation
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetConeOrientation(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetPosition
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetPosition(
    PVOID pThis,
    D3DVALUE x,
    D3DVALUE y,
    D3DVALUE z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundStream_SetFrequency
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_SetFrequency(
    PVOID pThis,
    DWORD dwFrequency);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetI3DL2Source
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetI3DL2Source(
    PVOID pThis,
    PVOID pds3db,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetOrientation
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetOrientation(
    LPDIRECTSOUND8 pThis,
    FLOAT xFront,
    FLOAT yFront,
    FLOAT zFront,
    FLOAT xTop,
    FLOAT yTop,
    FLOAT zTop,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetDistanceFactor
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetDistanceFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDistanceFactor,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetRolloffFactor
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetRolloffFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fRolloffFactor,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetDopplerFactor
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetDopplerFactor(
    LPDIRECTSOUND8 pThis,
    FLOAT fDopplerFactor,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetI3DL2Listener
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetI3DL2Listener(
    LPDIRECTSOUND8 pThis,
    PVOID pDummy, // TODO: fill this out
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetMixBinHeadroom
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetMixBinHeadroom(
    LPDIRECTSOUND8 pThis,
    DWORD dwMixBinMask,
    DWORD dwHeadroom);

// ******************************************************************
// * func: EmuIDirectSound8_SetPosition
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetPosition(
    LPDIRECTSOUND8 pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetVelocity
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetVelocity(
    LPDIRECTSOUND8 pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_SetAllParameters
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_SetAllParameters(
    LPDIRECTSOUND8 pThis,
    LPCDS3DLISTENER parameters,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSound8_CreateSoundBuffer
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_CreateSoundBuffer(
    LPDIRECTSOUND8 pThis,
    X_DSBUFFERDESC* pdsbd,
    X_CDirectSoundBuffer** ppBuffer,
    LPUNKNOWN pUnkOuter);

// ******************************************************************
// * func: EmuIDirectSound8_CreateSoundStream
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_CreateSoundStream(
    LPDIRECTSOUND8 pThis,
    X_DSSTREAMDESC* pdssd,
    X_CDirectSoundStream** ppStream,
    LPUNKNOWN pUnkOuter);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetBufferData
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetBufferData(
    X_CDirectSoundBuffer* pThis,
    LPVOID pvBufferData,
    DWORD dwBufferBytes);

HRESULT WINAPI EmuIDirectSoundBuffer8_SetNotificationPositions(
    X_CDirectSoundBuffer* pThis,
    DWORD dwNotifyCount,
    const DSBPOSITIONNOTIFY* paNotifies);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetOutputBuffer
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetOutputBuffer(
    X_CDirectSoundBuffer* pThis,
    X_CDirectSoundBuffer* pOutputBuffer);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Use3DVoiceData
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_Use3DVoiceData(
    X_CDirectSoundBuffer* pThis,
    BOOL bUse3DVoiceData);

HRESULT WINAPI EmuIDirectSoundStream_Use3DVoiceData(
    X_CDirectSoundStream* pThis,
    BOOL bUse3DVoiceData);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Set3DVoiceData / EmuIDirectSoundStream_Set3DVoiceData
// ******************************************************************
// IDirectSoundBuffer::Set3DVoiceData and the stream one apply a frame of
// calculator results without replacing the mixbin assignment.
HRESULT WINAPI EmuIDirectSoundBuffer8_Set3DVoiceData(
    X_CDirectSoundBuffer* pThis,
    PVOID pVoiceData);

HRESULT WINAPI EmuIDirectSoundStream_Set3DVoiceData(
    X_CDirectSoundStream* pThis,
    PVOID pVoiceData);

// ******************************************************************
// * func: EmuIDirectSound3DCalculator_Calculate3D / EmuIDirectSound3DCalculator_GetVoiceData
// ******************************************************************
// The standalone 3D calculator dsound.lib exports to titles that do their own
// 3D audio. Hooked at the calculator bodies, which every entry reaches.
VOID WINAPI EmuIDirectSound3DCalculator_Calculate3D(
    PVOID pListener,
    PVOID pBuffer);

VOID WINAPI EmuIDirectSound3DCalculator_GetVoiceData(
    PVOID pListener,
    PVOID pBuffer,
    PVOID pI3DL2Listener,
    PVOID pI3DL2Buffer,
    PVOID pVoiceData);

// ******************************************************************
// * func: EmuCDirectSoundVoice_AcceptSetter
// ******************************************************************
// Target of the patch-all setter sweeps (XDK 4627 and 5659 tables): every
// still-unhooked (this, argument) voice setter lands here. It must stay
// argument-blind, because the argument is whatever that setter takes.
HRESULT WINAPI EmuCDirectSoundVoice_AcceptSetter(
    PVOID pThis,
    PVOID pArgument);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetPitch / EmuIDirectSoundStream_SetPitch
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetPitch(
    X_CDirectSoundBuffer* pThis,
    LONG lPitch);

HRESULT WINAPI EmuIDirectSoundStream_SetPitch(
    X_CDirectSoundStream* pThis,
    LONG lPitch);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetVoiceProperties
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_GetVoiceProperties(
    X_CDirectSoundBuffer* pThis,
    X_DSVOICEPROPS* pVoiceProperties);

HRESULT WINAPI EmuIDirectSoundStream_GetVoiceProperties(
    X_CDirectSoundStream* pThis,
    X_DSVOICEPROPS* pVoiceProperties);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetFormat
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetFormat(
    X_CDirectSoundBuffer* pThis,
    const WAVEFORMATEX* pWaveFormat);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetPlayRegion
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetPlayRegion(
    X_CDirectSoundBuffer* pThis,
    DWORD dwPlayStart,
    DWORD dwPlayLength);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetLoopRegion
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetLoopRegion(
    X_CDirectSoundBuffer* pThis,
    DWORD dwLoopStart,
    DWORD dwLoopLength);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetVolume
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetVolume(
    X_CDirectSoundBuffer* pThis,
    LONG lVolume);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetHeadroom
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetHeadroom(
    X_CDirectSoundBuffer* pThis,
    DWORD dwHeadroom);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetCurrentPosition
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetCurrentPosition(
    X_CDirectSoundBuffer* pThis,
    DWORD dwNewPosition);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetCurrentPosition
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_GetCurrentPosition(
    X_CDirectSoundBuffer* pThis,
    PDWORD pdwCurrentPlayCursor,
    PDWORD pdwCurrentWriteCursor);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Stop
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_Stop(
    X_CDirectSoundBuffer* pThis);

// ******************************************************************
// * func: CMcpxBuffer thiscall shims (5849 LTCG flattened Play/Stop chain)
// ******************************************************************
// The LTCG build routes vtable callers straight to the low-level CMcpxBuffer
// methods; these shims translate thiscall to the stdcall Emu wrappers (the
// CMcpxBuffer object overlays X_CDirectSoundBuffer).
extern "C" VOID WINAPI EmuMcpxBuffer_Play();
extern "C" VOID WINAPI EmuMcpxBuffer_PlayStateGated();
extern "C" VOID WINAPI EmuMcpxBuffer_Stop();
extern "C" VOID WINAPI EmuMcpxApu_SetMixBinHeadroom();
extern "C" VOID WINAPI EmuMcpxApu_SynchPlayback();

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_StopEx
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_StopEx(
    X_CDirectSoundBuffer* pThis,
    LONGLONG rtTimeStamp,
    DWORD dwFlags);

HRESULT WINAPI EmuIDirectSoundBuffer8_SetEG(X_CDirectSoundBuffer* buffer, const void* descriptor);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetLFO(X_CDirectSoundBuffer* buffer, const void* descriptor);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetFilter(X_CDirectSoundBuffer* buffer, const void* descriptor);
HRESULT WINAPI EmuIDirectSoundBuffer8_Pause(X_CDirectSoundBuffer* buffer, DWORD mode);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Play
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_Play(
    X_CDirectSoundBuffer* pThis,
    DWORD dwReserved1,
    DWORD dwReserved2,
    DWORD dwFlags);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_PlayEx
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_PlayEx(
    X_CDirectSoundBuffer* pThis,
    LONGLONG rtTimeStamp,
    DWORD dwFlags);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Lock
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_Lock(
    X_CDirectSoundBuffer* pThis,
    DWORD dwOffset,
    DWORD dwBytes,
    LPVOID* ppvAudioPtr1,
    LPDWORD pdwAudioBytes1,
    LPVOID* ppvAudioPtr2,
    LPDWORD pdwAudioBytes2,
    DWORD dwFlags);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Unlock
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_Unlock(
    X_CDirectSoundBuffer* pThis,
    LPVOID pvLock1,
    DWORD dwLockSize1,
    LPVOID pvLock2,
    DWORD dwLockSize2);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetMixBins
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetMixBins3936(X_CDirectSoundBuffer* buffer, DWORD mask);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetMixBinVolumes3936(X_CDirectSoundBuffer* buffer, DWORD mask, const LONG* volumes);

HRESULT WINAPI EmuIDirectSoundBuffer8_SetMixBins(
    X_CDirectSoundBuffer* pThis,
    const X_DSMIXBINS* pMixBins);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_GetStatus
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_GetStatus(
    X_CDirectSoundBuffer* pThis,
    LPDWORD pdwStatus);

// ******************************************************************
// * func: EmuDirectSoundUseFullHRTF
// ******************************************************************
VOID WINAPI EmuDirectSoundUseFullHRTF();

// ******************************************************************
// * func: EmuXAudioDownloadEffectsImage
// ******************************************************************
HRESULT WINAPI EmuXAudioDownloadEffectsImage(
    LPCSTR pszImageName,
    LPVOID pImageLoc,
    DWORD dwFlags,
    LPVOID* ppImageDesc);

// ******************************************************************
// * func: EmuDirectSoundDoWork
// ******************************************************************
VOID WINAPI EmuDirectSoundDoWork();

// Host-FS helpers for XACT sources. Copy the guest routing into voice state.
HRESULT EmuDSoundSetVoiceMixBins(X_DSMixBinState* state, const X_DSMIXBINS* bins, bool volumesOnly);

// Host-FS helper for emulator-owned audio systems such as XACT. The returned
// DirectSound buffer owns a copy of the supplied PCM bytes.
HRESULT EmuDSoundCreateHostBuffer(
    const WAVEFORMATEX* pFormat,
    const BYTE* pData,
    DWORD dwSize,
    IDirectSoundBuffer** ppBuffer);

// ******************************************************************
// * func: EmuCDirectSoundStream_Flush
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundStream_Flush(X_CDirectSoundStream* pThis);

// ******************************************************************
// * func: EmuIDirectSoundStream_FlushEx
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_FlushEx(
    X_CDirectSoundStream* pThis,
    DWORD dwFlags,
    LONGLONG rtTimeStamp);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetEG
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetEG(
    X_CDirectSoundStream* pThis,
    LPVOID pEnvelopeDesc);
HRESULT WINAPI EmuIDirectSoundStream_SetFilter(X_CDirectSoundStream* stream, const void* descriptor);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetMixBins / EmuIDirectSoundStream_SetMixBinVolumes
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetMixBins(
    X_CDirectSoundStream* pThis,
    const X_DSMIXBINS* pMixBins);

HRESULT WINAPI EmuIDirectSoundStream_SetMixBinVolumes(
    X_CDirectSoundStream* pThis,
    const X_DSMIXBINS* pMixBins);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetOutputBuffer
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetOutputBuffer(
    X_CDirectSoundStream* pThis,
    X_CDirectSoundBuffer* pOutputBuffer);

// ******************************************************************
// * func: EmuIDirectSoundStream_SetFormat
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundStream_SetFormat(
    X_CDirectSoundStream* pThis,
    const WAVEFORMATEX* pWaveFormat);

// ******************************************************************
// * func: EmuCDirectSound_CommitDeferredSettings
// ******************************************************************
HRESULT WINAPI EmuCDirectSound_CommitDeferredSettings(
    X_CDirectSound* pThis);

// ******************************************************************
// * func: EmuIDirectSound8_GetCaps
// ******************************************************************
HRESULT WINAPI EmuIDirectSound8_GetCaps(
    LPDIRECTSOUND8 pThis,
    PVOID pDSCaps);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_Release
// ******************************************************************
ULONG WINAPI EmuIDirectSoundBuffer8_Release(
    X_CDirectSoundBuffer* pThis);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetMixBinVolumes
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetMixBinVolumes(
    X_CDirectSoundBuffer* pThis,
    const X_DSMIXBINS* pMixBins);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetFrequency
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetFrequency(
    X_CDirectSoundBuffer* pThis,
    DWORD dwFrequency);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetConeAngles
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetConeAngles(
    X_CDirectSoundBuffer* pThis,
    DWORD dwInsideConeAngle,
    DWORD dwOutsideConeAngle,
    DWORD dwApply);

// ******************************************************************
// * func: EmuIDirectSoundBuffer8_SetI3DL2Source
// ******************************************************************
HRESULT WINAPI EmuIDirectSoundBuffer8_SetI3DL2Source(
    X_CDirectSoundBuffer* pThis,
    LPVOID pds3db,
    DWORD dwApply);

HRESULT WINAPI EmuIDirectSoundBuffer8_SetPosition(X_CDirectSoundBuffer* buffer, FLOAT x, FLOAT y, FLOAT z, DWORD apply);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetMinDistance(X_CDirectSoundBuffer* buffer, FLOAT distance, DWORD apply);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetMaxDistance(X_CDirectSoundBuffer* buffer, FLOAT distance, DWORD apply);
HRESULT WINAPI EmuIDirectSoundBuffer8_SetRolloffFactor(X_CDirectSoundBuffer* buffer, FLOAT factor, DWORD apply);

// ******************************************************************
// * func: EmuCDirectSoundBuffer_SetDeferred3dVector
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundBuffer_SetDeferred3dVector(
    X_CDirectSoundBuffer* pThis,
    FLOAT x,
    FLOAT y,
    FLOAT z,
    DWORD dwApply);

// ******************************************************************
// * func: EmuCDirectSoundBuffer_SetDeferred3dParam
// ******************************************************************
HRESULT WINAPI EmuCDirectSoundBuffer_SetDeferred3dParam(
    X_CDirectSoundBuffer* pThis,
    DWORD dwArg1,
    DWORD dwArg2);

#endif
