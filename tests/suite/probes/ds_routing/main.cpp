// ds_routing -- what SetOutputBuffer does. A voice routed into a
// DSBCAPS_MIXIN buffer is heard through that buffer -- on its mixbins, at its
// mixbin volumes and its SetVolume, at the pitch set on it -- instead of on
// its own mixbins. The guest side checks the assignment GetVoiceProperties
// reports and the pitch; the audible outcome is checked by the runner against
// the [[audio_tone]] tables in probe.toml, from a loopback recording of this
// run.
//
// CDirectSoundVoiceSettings::SetOutputBuffer puts the voice on the buffer's
// input mixbin (DSMIXBIN_SUBMIX for a MIXIN buffer), one copy per channel,
// and drops its own assignment. SetMixBins after that adds mixbins ahead of
// the input mixbin; SetOutputBuffer(NULL) removes the input mixbin and keeps
// those, so a voice left with nothing is silent. A channel is mixed at its
// share of the voice's power (-6 dB for one of two). CMcpxVoiceClient::
// ConvertPitchValue adds the buffer's pitch to the pitch of the voices routed
// into it, and a MIXIN buffer's own pitch is 0: none is ever applied to it.
//
// The sources are mono, so that every path is exact. Host DirectSound has one
// volume and a pan per buffer: a stereo voice keeps its own channels where the
// hardware sums them into the buffer's one input, and a voice on both its own
// mixbins and the input mixbin is not summed either. That step is checked
// through GetVoiceProperties only, and is not played.
//
// Every sound is the same 1000 Hz sine at half amplitude, 400 ms long and
// 400 ms apart; the recording is split on those gaps and matched to the
// tables in order, so the silent steps have no table.
#include "xdk_xtrace.h"

#include <math.h>

#define TONE_HZ   1000.0
#define AMPLITUDE 0.5
#define TONE_MS   400u
#define GAP_MS    400u

#define BUFFER_SAMPLES 15876u // 720 cycles at 22050 Hz: the loop wraps seamlessly
#define PACKET_FRAMES  6615u  // 300 ms at 22050 Hz
#define PACKETS        2u

static short g_mono[BUFFER_SAMPLES];
static short g_packets[PACKETS][PACKET_FRAMES];
static DWORD g_status[PACKETS];
// The stream writes completion sizes asynchronously, after submit returns.
static DWORD g_completed[PACKETS];

static VOID CALLBACK stream_callback(LPVOID stream_context, LPVOID packet_context, DWORD status)
{
    (void)stream_context;
    const DWORD index = (DWORD)packet_context;
    if(index < PACKETS)
    {
        g_status[index] = status;
    }
}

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

static void fill_sine(short* pSamples, DWORD frames, DWORD rate)
{
    for(DWORD i = 0; i < frames; ++i)
    {
        const double phase = 2.0 * 3.14159265358979323846 * TONE_HZ * (double)i / (double)rate;
        pSamples[i] = (SHORT)(AMPLITUDE * sin(phase) * 32767.0);
    }
}

// Keeps the emulator's stream pump running for a while.
static void pump(DWORD milliseconds)
{
    for(DWORD elapsed = 0; elapsed < milliseconds; elapsed += 10)
    {
        DirectSoundDoWork();
        Sleep(10);
    }
}

// Plays the static buffer for a tone, then leaves a gap.
static void sound(LPDIRECTSOUNDBUFFER pBuffer)
{
    IDirectSoundBuffer_Play(pBuffer, 0, 0, DSBPLAY_LOOPING);
    pump(TONE_MS);
    IDirectSoundBuffer_Stop(pBuffer);
    pump(GAP_MS);
}

static void submit(LPDIRECTSOUNDSTREAM pStream, DWORD index)
{
    g_completed[index] = 0xFFFFFFFF;
    XMEDIAPACKET packet;
    ZeroMemory(&packet, sizeof(packet));
    packet.pvBuffer = g_packets[index];
    packet.dwMaxSize = sizeof(g_packets[index]);
    packet.pdwCompletedSize = &g_completed[index];
    packet.pdwStatus = &g_status[index];
    packet.pContext = (LPVOID)index;
    IDirectSoundStream_Process(pStream, &packet, NULL);
}

// Plays the stream's queued packets for a tone, then leaves a gap.
static void stream_sound(LPDIRECTSOUNDSTREAM pStream)
{
    IDirectSoundStream_Pause(pStream, DSSTREAMPAUSE_RESUME);
    submit(pStream, 0);
    submit(pStream, 1);
    pump(TONE_MS);
    IDirectSoundStream_Pause(pStream, DSSTREAMPAUSE_PAUSE);
    IDirectSoundStream_Flush(pStream);
    pump(GAP_MS);
}

static BOOL get_buffer_properties(LPDIRECTSOUNDBUFFER pBuffer, DSVOICEPROPS* pProps)
{
    memset(pProps, 0xA5, sizeof(*pProps));
    pProps->dwMixBinCount = 0xFFFFFFFF;
    return SUCCEEDED(IDirectSoundBuffer_GetVoiceProperties(pBuffer, pProps));
}

static BOOL get_stream_properties(LPDIRECTSOUNDSTREAM pStream, DSVOICEPROPS* pProps)
{
    memset(pProps, 0xA5, sizeof(*pProps));
    pProps->dwMixBinCount = 0xFFFFFFFF;
    return SUCCEEDED(IDirectSoundStream_GetVoiceProperties(pStream, pProps));
}

// Checks a reported assignment: the mixbins in order, each at the volume
// given. A 2D voice starts with 6 dB of headroom, so with nothing set on it
// or on the buffer's mixbins a pair is reported at -600.
static void check_assignment(const char* name, const DSVOICEPROPS* pProps,
                             DWORD count, const DWORD* pMixBins, LONG lVolume)
{
    char label[80];
    xt_chk_u32(name, count, pProps->dwMixBinCount);
    for(DWORD i = 0; i < count; ++i)
    {
        _snprintf(label, sizeof(label) - 1, "%s_bin%u", name, i);
        label[sizeof(label) - 1] = 0;
        xt_chk_u32(label, pMixBins[i], pProps->MixBinVolumePairs[i].dwMixBin);
        _snprintf(label, sizeof(label) - 1, "%s_vol%u", name, i);
        label[sizeof(label) - 1] = 0;
        xt_chk(label, lVolume, pProps->MixBinVolumePairs[i].lVolume);
    }
}

static const DSMIXBINVOLUMEPAIR g_both[2] = {
    { DSMIXBIN_FRONT_LEFT, 0 },
    { DSMIXBIN_FRONT_RIGHT, 0 },
};
static const DSMIXBINVOLUMEPAIR g_right[1] = {
    { DSMIXBIN_FRONT_RIGHT, 0 },
};
static const DWORD g_inputMixBin[1] = { DSMIXBIN_SUBMIX };
static const DWORD g_frontBoth[2] = { DSMIXBIN_FRONT_LEFT, DSMIXBIN_FRONT_RIGHT };
static const DWORD g_frontBothAndInput[3] = {
    DSMIXBIN_FRONT_LEFT, DSMIXBIN_FRONT_RIGHT, DSMIXBIN_SUBMIX
};

void __cdecl main()
{
    xt_begin("ds_routing");

    // An unhooked entry point would run the XDK's own code against the
    // emulator's buffer object, so nothing is called unless all are hooked.
    // (A stream's SetOutputBuffer reaches the hook from the XDK's own code.)
    const int hooked = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetOutputBuffer) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_GetVoiceProperties) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMixBins) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetVolume) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPitch) &&
                       xt_is_hle_patched((const void*)IDirectSoundStream_GetVoiceProperties);
    xt_chk("routing.entry_points_hooked", 1, hooked);
    if(!hooked)
    {
        xt_end_and_exit();
    }

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("routing.device_created", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
    {
        xt_end_and_exit();
    }

    const LONG pitchDefault = XAudioCalculatePitch(22050);
    xt_emitf("EV   routing.library_pitch default=%ld", pitchDefault);

    // The mix-in buffer: no format, no bytes, the two front speakers.
    DSMIXBINS both = { 2, const_cast<DSMIXBINVOLUMEPAIR*>(g_both) };
    DSMIXBINS rightOnly = { 1, const_cast<DSMIXBINVOLUMEPAIR*>(g_right) };
    DSBUFFERDESC mixDesc;
    ZeroMemory(&mixDesc, sizeof(mixDesc));
    mixDesc.dwSize = sizeof(mixDesc);
    mixDesc.dwFlags = DSBCAPS_MIXIN;
    mixDesc.dwBufferBytes = 0;
    mixDesc.lpwfxFormat = NULL;
    mixDesc.lpMixBins = &both;
    mixDesc.dwInputMixBin = 0;

    LPDIRECTSOUNDBUFFER pMix = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &mixDesc, &pMix, NULL);
    xt_chk("routing.mix_created", 1, SUCCEEDED(hr) && pMix != NULL);
    if(FAILED(hr) || pMix == NULL)
    {
        pDS->Release();
        xt_end_and_exit();
    }

    // A 22050 Hz mono buffer, the source.
    fill_sine(g_mono, BUFFER_SAMPLES, 22050);
    WAVEFORMATEX format;
    zero_format(&format, 1, 22050);
    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = 0;
    dsbd.dwBufferBytes = sizeof(g_mono);
    dsbd.lpwfxFormat = &format;

    LPDIRECTSOUNDBUFFER pSource = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pSource, NULL);
    xt_chk("routing.source_created", 1, SUCCEEDED(hr) && pSource != NULL);
    if(FAILED(hr) || pSource == NULL)
    {
        pMix->Release();
        pDS->Release();
        xt_end_and_exit();
    }
    xt_chk("routing.source_data_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetBufferData(pSource, g_mono, sizeof(g_mono))));

    DSVOICEPROPS props;

    // As created: on the default mixbins, the sine at its own frequency and
    // level.
    xt_chk("routing.source_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.source_default", &props, 2, g_frontBoth, -600);
    xt_chk("routing.source_pitch", pitchDefault, props.lPitch);
    sound(pSource);

    // Routed: on the buffer's input mixbin alone. The buffer is at volume 0
    // on both speakers, and a mono channel keeps its whole power: routing by
    // itself changes nothing audible.
    hr = IDirectSoundBuffer_SetOutputBuffer(pSource, pMix);
    xt_chk("routing.output_hr", 1, hr == DS_OK);
    xt_chk("routing.routed_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.routed", &props, 1, g_inputMixBin, -600);
    xt_chk("routing.routed_pitch", pitchDefault, props.lPitch);
    sound(pSource);

    // The buffer's volume is heard from the voices it plays.
    hr = IDirectSoundBuffer_SetVolume(pMix, -1000);
    xt_chk("routing.bus_volume_hr", 1, hr == DS_OK);
    sound(pSource);

    // So are its mixbins.
    hr = IDirectSoundBuffer_SetMixBins(pMix, &rightOnly);
    xt_chk("routing.bus_right_hr", 1, hr == DS_OK);
    sound(pSource);
    hr = IDirectSoundBuffer_SetMixBins(pMix, &both);
    xt_chk("routing.bus_mixbins_restored_hr", 1, hr == DS_OK);
    hr = IDirectSoundBuffer_SetVolume(pMix, 0);
    xt_chk("routing.bus_volume_restored_hr", 1, hr == DS_OK);

    // And its pitch: one octave up on the buffer is one octave up on the
    // source, while the buffer itself stays at pitch 0.
    hr = IDirectSoundBuffer_SetPitch(pMix, 4096);
    xt_chk("routing.bus_pitch_hr", 1, hr == DS_OK);
    xt_chk("routing.pitched_properties_hr", 1, get_buffer_properties(pSource, &props));
    xt_chk("routing.source_pitched", pitchDefault + 4096, props.lPitch);
    sound(pSource);
    hr = IDirectSoundBuffer_SetPitch(pMix, 0);
    xt_chk("routing.bus_pitch_restored_hr", 1, hr == DS_OK);
    xt_chk("routing.restored_properties_hr", 1, get_buffer_properties(pSource, &props));
    xt_chk("routing.source_pitch_restored", pitchDefault, props.lPitch);

    // "You're free to call SetMixBins after that": the mixbins given, then
    // the input mixbin. (Not played: the host cannot sum the two paths.)
    hr = IDirectSoundBuffer_SetMixBins(pSource, &both);
    xt_chk("routing.source_mixbins_hr", 1, hr == DS_OK);
    xt_chk("routing.direct_and_routed_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.direct_and_routed", &props, 3, g_frontBothAndInput, -600);

    // "They'll be preserved if you call SetOutputBuffer(NULL)."
    hr = IDirectSoundBuffer_SetOutputBuffer(pSource, NULL);
    xt_chk("routing.unrouted_hr", 1, hr == DS_OK);
    xt_chk("routing.unrouted_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.unrouted", &props, 2, g_frontBoth, -600);
    sound(pSource);

    // Left on the input mixbin alone, the voice has nothing left once it is
    // un-routed: it plays, and nothing is heard (no table for it).
    hr = IDirectSoundBuffer_SetOutputBuffer(pSource, pMix);
    xt_chk("routing.routed_again_hr", 1, hr == DS_OK);
    hr = IDirectSoundBuffer_SetMixBins(pSource, NULL);
    xt_chk("routing.source_defaults_hr", 1, hr == DS_OK);
    xt_chk("routing.input_only_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.input_only", &props, 1, g_inputMixBin, -600);
    hr = IDirectSoundBuffer_SetOutputBuffer(pSource, NULL);
    xt_chk("routing.unrouted_again_hr", 1, hr == DS_OK);
    xt_chk("routing.nothing_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.nothing", &props, 0, NULL, 0);
    sound(pSource);

    // The defaults put it back on the speakers.
    hr = IDirectSoundBuffer_SetMixBins(pSource, NULL);
    xt_chk("routing.source_defaults_again_hr", 1, hr == DS_OK);
    xt_chk("routing.source_default_again_properties_hr", 1, get_buffer_properties(pSource, &props));
    check_assignment("routing.source_default_again", &props, 2, g_frontBoth, -600);
    sound(pSource);

    xt_chk("routing.source_release_hr", 1, SUCCEEDED(IDirectSoundBuffer_Release(pSource)));

    // The same on a mono 22050 Hz stream.
    for(DWORD i = 0; i < PACKETS; ++i)
    {
        fill_sine(g_packets[i], PACKET_FRAMES, 22050);
    }
    zero_format(&format, 1, 22050);
    DSSTREAMDESC descriptor;
    ZeroMemory(&descriptor, sizeof(descriptor));
    descriptor.dwMaxAttachedPackets = PACKETS;
    descriptor.lpwfxFormat = &format;
    descriptor.lpfnCallback = stream_callback;

    LPDIRECTSOUNDSTREAM pStream = NULL;
    hr = DirectSoundCreateStream(&descriptor, &pStream);
    xt_chk("routing.stream_created", 1, SUCCEEDED(hr) && pStream != NULL);
    if(FAILED(hr) || pStream == NULL)
    {
        pMix->Release();
        pDS->Release();
        xt_end_and_exit();
    }

    stream_sound(pStream);
    xt_chk_u32("routing.stream_packet_played", (DWORD)XMEDIAPACKET_STATUS_SUCCESS, g_status[0]);

    hr = IDirectSoundStream_SetOutputBuffer(pStream, pMix);
    xt_chk("routing.stream_output_hr", 1, hr == DS_OK);
    xt_chk("routing.stream_routed_properties_hr", 1, get_stream_properties(pStream, &props));
    check_assignment("routing.stream_routed", &props, 1, g_inputMixBin, -600);
    xt_chk("routing.stream_pitch", pitchDefault, props.lPitch);
    stream_sound(pStream);

    // Un-routed with nothing else behind it: silent (no table for it).
    hr = IDirectSoundStream_SetOutputBuffer(pStream, NULL);
    xt_chk("routing.stream_unrouted_hr", 1, hr == DS_OK);
    xt_chk("routing.stream_unrouted_properties_hr", 1, get_stream_properties(pStream, &props));
    check_assignment("routing.stream_unrouted", &props, 0, NULL, 0);
    stream_sound(pStream);

    xt_chk("routing.stream_release_hr", 1, SUCCEEDED(IDirectSoundStream_Release(pStream)));
    xt_chk("routing.mix_release_hr", 1, SUCCEEDED(IDirectSoundBuffer_Release(pMix)));
    pDS->Release();
    xt_end_and_exit();
}
