// ds_3d_calculator -- verification that the standalone 3D calculator dsound.lib
// exports to titles is hooked, and that its calls are accepted without
// disturbing a voice's mixbin assignment.
//
// IDirectSound3DCalculator_Calculate3D, IDirectSound3DCalculator_GetVoiceData
// and IDirectSoundBuffer/Stream_Set3DVoiceData are undocumented dsound.lib
// exports: no XDK header declares them. A title that does its own 3D audio
// runs the calculator on listener and buffer records of its own, then hands
// the voice data it gets to Set3DVoiceData every frame. Un-hooked, that
// library code dispatches through a table only the XDK's own DirectSoundCreate
// initialises -- which the HLE replaces -- so the title's first 3D voice calls
// through a null pointer.
//
// The emulator does not model the calculator. The calls are hooked, return,
// and leave the voice's assignment as the title set it; those are the
// properties checked here, not the 3D arithmetic. The records are oversized
// zeroed byte arrays: their layout is not public.
#include "xdk_xtrace.h"

// The undocumented exports, named as the library decorates them.
extern "C" {
void WINAPI IDirectSound3DCalculator_Calculate3D(void* pListener, void* pBuffer);
void WINAPI IDirectSound3DCalculator_GetVoiceData(const void* pListener, const void* pBuffer,
                                                  const void* pI3DL2Listener,
                                                  const void* pI3DL2Buffer, void* pVoiceData);
HRESULT WINAPI IDirectSoundBuffer_Set3DVoiceData(LPDIRECTSOUNDBUFFER pBuffer,
                                                 const void* pVoiceData);
HRESULT WINAPI IDirectSoundStream_Set3DVoiceData(LPDIRECTSOUNDSTREAM pStream,
                                                 const void* pVoiceData);
}

// --------------------------------------------------------------------------
// HLE-patch detection (as hle_resolve does it)
// --------------------------------------------------------------------------
#define GUEST_TOP 0x04000000UL

static DWORD jump_target(const unsigned char* p)
{
    return (DWORD)(p + 5) + *(const DWORD*)(p + 1);
}

static int is_hle_patched(const void* fn)
{
    const unsigned char* p = (const unsigned char*)fn;
    // A frame thunk some entries use: push ebp; mov ebp, esp; pop ebp; jmp.
    if(p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && p[3] == 0x5D && p[4] == 0xE9)
    {
        p += 4;
    }
    if(p[0] != 0xE9)
    {
        return 0;
    }
    DWORD tgt = jump_target(p);
    if(tgt >= GUEST_TOP)
    {
        return 1;
    }
    // Follow one guest-local jump (linker thunk) and re-test.
    p = (const unsigned char*)tgt;
    return p[0] == 0xE9 && jump_target(p) >= GUEST_TOP;
}

// --------------------------------------------------------------------------
// voices
// --------------------------------------------------------------------------
#define PCM_BYTES 32768u

static void zero_format(WAVEFORMATEX* pFormat, DWORD channels, DWORD rate)
{
    ZeroMemory(pFormat, sizeof(*pFormat));
    pFormat->wFormatTag = WAVE_FORMAT_PCM;
    pFormat->nChannels = (WORD)channels;
    pFormat->nSamplesPerSec = rate;
    pFormat->wBitsPerSample = 16;
    pFormat->nBlockAlign = (WORD)(channels * 2);
    pFormat->nAvgBytesPerSec = rate * channels * 2;
}

static const DSMIXBINVOLUMEPAIR g_centerPairs[1] = {
    { DSMIXBIN_FRONT_CENTER, 0 },
};

// A voice that reports exactly these properties before and after a
// Set3DVoiceData call kept its assignment.
static int read_properties(LPDIRECTSOUNDBUFFER pBuffer, DSVOICEPROPS* pProps)
{
    ZeroMemory(pProps, sizeof(*pProps));
    return SUCCEEDED(IDirectSoundBuffer_GetVoiceProperties(pBuffer, pProps));
}

static int read_stream_properties(LPDIRECTSOUNDSTREAM pStream, DSVOICEPROPS* pProps)
{
    ZeroMemory(pProps, sizeof(*pProps));
    return SUCCEEDED(IDirectSoundStream_GetVoiceProperties(pStream, pProps));
}

static int same_properties(const DSVOICEPROPS* pLeft, const DSVOICEPROPS* pRight)
{
    return memcmp(pLeft, pRight, sizeof(*pLeft)) == 0;
}

void __cdecl main()
{
    xt_begin("ds_3d_calculator");

    const int calculateHooked = is_hle_patched((const void*)IDirectSound3DCalculator_Calculate3D);
    const int getVoiceDataHooked = is_hle_patched((const void*)IDirectSound3DCalculator_GetVoiceData);
    const int bufferSetHooked = is_hle_patched((const void*)IDirectSoundBuffer_Set3DVoiceData);
    const int streamSetHooked = is_hle_patched((const void*)IDirectSoundStream_Set3DVoiceData);
    xt_chk("calc.calculate3d_hooked", 1, calculateHooked);
    xt_chk("calc.getvoicedata_hooked", 1, getVoiceDataHooked);
    xt_chk("calc.buffer_set_hooked", 1, bufferSetHooked);
    xt_chk("calc.stream_set_hooked", 1, streamSetHooked);

    // An un-hooked entry is the library code this probe exists to show is not
    // reachable: calling it faults instead of failing a check.
    if(!(calculateHooked && getVoiceDataHooked && bufferSetHooked && streamSetHooked))
    {
        xt_end_and_exit();
    }

    BYTE listener[256];
    BYTE buffer[256];
    BYTE i3dl2Listener[256];
    BYTE i3dl2Buffer[256];
    BYTE voiceData[256];
    ZeroMemory(listener, sizeof(listener));
    ZeroMemory(buffer, sizeof(buffer));
    ZeroMemory(i3dl2Listener, sizeof(i3dl2Listener));
    ZeroMemory(i3dl2Buffer, sizeof(i3dl2Buffer));
    ZeroMemory(voiceData, sizeof(voiceData));

    IDirectSound3DCalculator_Calculate3D(listener, buffer);
    xt_chk("calc.calculate3d_returned", 1, 1);
    IDirectSound3DCalculator_GetVoiceData(listener, buffer, i3dl2Listener, i3dl2Buffer, voiceData);
    xt_chk("calc.getvoicedata_returned", 1, 1);

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("calc.device_created", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
    {
        xt_end_and_exit();
    }

    DSMIXBINS center;
    center.dwMixBinCount = 1;
    center.lpMixBinVolumePairs = g_centerPairs;

    // A buffer on the front-center mixbin.
    WAVEFORMATEX format;
    zero_format(&format, 2, 22050);
    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwBufferBytes = PCM_BYTES;
    dsbd.lpwfxFormat = &format;
    dsbd.lpMixBins = &center;
    dsbd.dwInputMixBin = 0;

    LPDIRECTSOUNDBUFFER pBuffer = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuffer, NULL);
    xt_chk("calc.buffer_created", 1, SUCCEEDED(hr) && pBuffer != NULL);

    // A stream on the front-center mixbin.
    WAVEFORMATEX streamFormat;
    zero_format(&streamFormat, 2, 44100);
    DSSTREAMDESC descriptor;
    ZeroMemory(&descriptor, sizeof(descriptor));
    descriptor.dwMaxAttachedPackets = 2;
    descriptor.lpwfxFormat = &streamFormat;
    descriptor.lpMixBins = &center;

    LPDIRECTSOUNDSTREAM pStream = NULL;
    hr = DirectSoundCreateStream(&descriptor, &pStream);
    xt_chk("calc.stream_created", 1, SUCCEEDED(hr) && pStream != NULL);

    if(pBuffer != NULL)
    {
        DSVOICEPROPS before;
        DSVOICEPROPS after;
        const int read = read_properties(pBuffer, &before);
        hr = IDirectSoundBuffer_Set3DVoiceData(pBuffer, voiceData);
        xt_chk("calc.buffer_set_hr", 1, hr == DS_OK);
        read_properties(pBuffer, &after);
        xt_chk("calc.buffer_assignment_kept", 1,
               read && before.dwMixBinCount == 1 && same_properties(&before, &after));
        IDirectSoundBuffer_Release(pBuffer);
    }

    if(pStream != NULL)
    {
        DSVOICEPROPS before;
        DSVOICEPROPS after;
        const int read = read_stream_properties(pStream, &before);
        hr = IDirectSoundStream_Set3DVoiceData(pStream, voiceData);
        xt_chk("calc.stream_set_hr", 1, hr == DS_OK);
        read_stream_properties(pStream, &after);
        xt_chk("calc.stream_assignment_kept", 1,
               read && before.dwMixBinCount == 1 && same_properties(&before, &after));
        IDirectSoundStream_Release(pStream);
    }

    pDS->Release();
    xt_end_and_exit();
}
