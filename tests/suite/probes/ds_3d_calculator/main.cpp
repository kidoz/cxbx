// Check the standalone DirectSound calculator and its buffer and stream consumers.
// These exports are absent from public XDK headers. Keep the patch guards:
// the native implementations need dispatch tables the HLE device does not set up.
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

    // The calculator embeds the public listener and buffer fields after two
    // masks, omitting dwSize. The last stage contains the derived quantities.
    struct Listener
    {
        DWORD changes, valid;
        float position[3], velocity[3], front[3], up[3], distance, rolloff, doppler, right[3];
    };
    struct Source
    {
        DWORD changes, valid;
        float position[3], velocity[3];
        DWORD inside, outside;
        float orientation[3];
        LONG coneVolume;
        float minimum, maximum;
        DWORD mode;
        float distance, rolloff, doppler;
        const float* points;
        DWORD count, flags;
        float direction[3], range, speed, theta, azimuth, elevation;
    };
    struct Result
    {
        DWORD changes;
        LONG distance, cone, front, rear, sides, center, direct, room, pitch;
        float azimuth, elevation;
        DWORD filters[2];
    };
    Listener ear = { 0 };
    Source source = { 0 };
    Result result = { 0 };
    ear.changes = 7;
    ear.front[2] = ear.up[1] = ear.distance = ear.rolloff = ear.doppler = 1;
    source.changes = 0x07ff0000;
    source.position[0] = 2;
    source.velocity[0] = -171;
    source.inside = source.outside = 360;
    source.orientation[2] = source.minimum = source.distance = source.rolloff = source.doppler = 1;
    source.maximum = 3;
    float curve = 0;
    source.points = &curve;
    source.count = 1;
    IDirectSound3DCalculator_Calculate3D(&ear, &source);
    xt_chk("calc.range", 1, source.range == 2 && source.direction[0] == 1);
    xt_chk("calc.direction", 1, source.azimuth > 89.99f && source.azimuth < 90.01f && source.elevation == 0);
    xt_chk("calc.valid", 1, (source.valid & 0xf8000000) == 0xf8000000);
    IDirectSound3DCalculator_GetVoiceData(&ear, &source, NULL, NULL, &result);
    xt_chk("calc.curve", 1, result.distance == -602);
    xt_chk("calc.pitch", 1, result.pitch == 2396);
    xt_chk("calc.mask", 1, (result.changes & 0x61) == 0x61 && result.azimuth == source.azimuth);
    result.changes = 0;
    IDirectSound3DCalculator_GetVoiceData(&ear, &source, NULL, NULL, &result);
    xt_chk("calc.unchanged", 0, result.changes);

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
        result.changes = 0x61;
        hr = IDirectSoundBuffer_Set3DVoiceData(pBuffer, &result);
        xt_chk("calc.buffer_spatial", 1,
               SUCCEEDED(hr) && read_properties(pBuffer, &after) &&
                   after.l3DDistanceVolume == -602 && after.l3DDopplerPitch == 2396 &&
                   after.lPitch == before.lPitch + 2396 && after.dwMixBinCount == 1 &&
                   after.MixBinVolumePairs[0].dwMixBin == DSMIXBIN_FRONT_CENTER);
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
        result.changes = 0x61;
        hr = IDirectSoundStream_Set3DVoiceData(pStream, &result);
        xt_chk("calc.stream_spatial", 1,
               SUCCEEDED(hr) && read_stream_properties(pStream, &after) &&
                   after.l3DDistanceVolume == -602 && after.l3DDopplerPitch == 2396 &&
                   after.lPitch == before.lPitch + 2396 && after.dwMixBinCount == 1 &&
                   after.MixBinVolumePairs[0].dwMixBin == DSMIXBIN_FRONT_CENTER);
        IDirectSoundStream_Release(pStream);
    }

    pDS->Release();
    xt_end_and_exit();
}
