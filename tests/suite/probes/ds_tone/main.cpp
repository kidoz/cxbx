// ds_tone -- what the emulator sends to the speakers when a title bends a
// voice: pitch, per-mixbin volume, the mix-bin assignment and the voice
// volume. The guest side checks that the calls succeed and that
// GetVoiceProperties reports the pitch set; the audible outcome -- frequency,
// level and left/right balance of each sound -- is checked by the runner
// against the [[audio_tone]] tables in probe.toml, from a loopback recording
// of this run.
//
// Pitch on Xbox is absolute. A voice plays at 48000 * 2^(pitch/4096) samples a
// second whatever its format says, and it starts at XAudioCalculatePitch of
// its format's rate; so SetPitch(XAudioCalculatePitch(44100)) plays a 22050 Hz
// buffer an octave up and XAudioCalculatePitch(11025) an octave down. Volume
// is hundredths of a decibel: the voice's mixbin volumes and its SetVolume
// add, and a 2D voice starts with 600 of headroom (6 dB) below what it sets:
// the sine below reaches the speakers at about -15 dBFS. A mono buffer sits
// on both front speakers by default, and a voice on no mixbin at all is
// silent.
//
// The PCM sounds use a 1000 Hz sine at half amplitude, 400 ms long and
// 400 ms apart. Two ADPCM tones check a stream format change and a static
// buffer play region. The runner matches recorded sounds to the tables in
// order, skipping the silent step. ds_voice_properties checks SetFrequency.
#include "xdk_xtrace.h"

#include <math.h>

#define TONE_HZ   1000.0
#define AMPLITUDE 0.5
#define TONE_MS   400u
#define GAP_MS    400u

#define BUFFER_SAMPLES 15876u // 720 cycles at 22050 Hz: the loop wraps seamlessly
#define PACKET_FRAMES  13230u // 300 ms at 44100 Hz
#define PACKETS        2u

static short g_mono[BUFFER_SAMPLES];
static short g_packets[PACKETS][PACKET_FRAMES * 2];
static DWORD g_status[PACKETS];

static int marker_exists(const char* path)
{
    HANDLE file = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    if(file == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    CloseHandle(file);
    return 1;
}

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

static void fill_sine(short* pSamples, DWORD frames, DWORD channels, DWORD rate)
{
    for(DWORD i = 0; i < frames; ++i)
    {
        const double phase = 2.0 * 3.14159265358979323846 * TONE_HZ * (double)i / (double)rate;
        const SHORT sample = (SHORT)(AMPLITUDE * sin(phase) * 32767.0);
        for(DWORD c = 0; c < channels; ++c)
        {
            pSamples[i * channels + c] = sample;
        }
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

static LONG reported_pitch(LPDIRECTSOUNDBUFFER pBuffer)
{
    DSVOICEPROPS props;
    memset(&props, 0xA5, sizeof(props));
    props.dwMixBinCount = 0xFFFFFFFF;
    if(FAILED(IDirectSoundBuffer_GetVoiceProperties(pBuffer, &props)) ||
       props.dwMixBinCount > DSMIXBIN_ASSIGNMENT_MAX)
    {
        return -1;
    }
    return props.lPitch;
}

static void submit(LPDIRECTSOUNDSTREAM pStream, DWORD index)
{
    XMEDIAPACKET packet;
    ZeroMemory(&packet, sizeof(packet));
    packet.pvBuffer = g_packets[index];
    packet.dwMaxSize = sizeof(g_packets[index]);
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

static const DSMIXBINVOLUMEPAIR g_bothQuiet[2] = {
    { DSMIXBIN_FRONT_LEFT, -2000 },
    { DSMIXBIN_FRONT_RIGHT, -2000 },
};
static const DSMIXBINVOLUMEPAIR g_left[1] = {
    { DSMIXBIN_FRONT_LEFT, 0 },
};
static const DSMIXBINVOLUMEPAIR g_right[1] = {
    { DSMIXBIN_FRONT_RIGHT, 0 },
};

void __cdecl main()
{
    xt_begin("ds_tone");

    // An unhooked entry point would run the XDK's own code against the
    // emulator's buffer object, so nothing is called unless all are hooked.
    const int hooked = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPitch) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPlayRegion) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetLoopRegion) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetCurrentPosition) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_GetCurrentPosition) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_GetStatus) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMixBins) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMixBinVolumes) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetVolume) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_GetVoiceProperties) &&
                       xt_is_hle_patched((const void*)IDirectSoundStream_SetPitch) &&
                       xt_is_hle_patched((const void*)IDirectSoundStream_SetVolume) &&
                       xt_is_hle_patched((const void*)IDirectSoundStream_SetFormat);
    xt_chk("tone.entry_points_hooked", 1, hooked);
    if(!hooked)
    {
        xt_end_and_exit();
    }

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("tone.device_created", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
    {
        xt_end_and_exit();
    }

    const LONG pitchDefault = XAudioCalculatePitch(22050);
    const LONG pitchUp = XAudioCalculatePitch(44100);
    const LONG pitchDown = XAudioCalculatePitch(11025);
    xt_emitf("EV   tone.library_pitch default=%ld up=%ld down=%ld",
             pitchDefault, pitchUp, pitchDown);

    // A 22050 Hz mono buffer on the default mixbins: both front speakers.
    fill_sine(g_mono, BUFFER_SAMPLES, 1, 22050);
    WAVEFORMATEX format;
    zero_format(&format, 1, 22050);
    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = 0;
    dsbd.dwBufferBytes = sizeof(g_mono);
    dsbd.lpwfxFormat = &format;

    LPDIRECTSOUNDBUFFER pBuffer = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuffer, NULL);
    xt_chk("tone.buffer_created", 1, SUCCEEDED(hr) && pBuffer != NULL);
    if(FAILED(hr) || pBuffer == NULL)
    {
        xt_end_and_exit();
    }
    xt_chk("tone.buffer_data_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetBufferData(pBuffer, g_mono, sizeof(g_mono))));
    xt_chk("tone.buffer_default_pitch", pitchDefault, reported_pitch(pBuffer));
    // Nothing set on the voice: its pairs are 6 dB down, the headroom a 2D
    // voice starts with.
    DSVOICEPROPS props;
    memset(&props, 0xA5, sizeof(props));
    props.dwMixBinCount = 0xFFFFFFFF;
    hr = IDirectSoundBuffer_GetVoiceProperties(pBuffer, &props);
    xt_chk("tone.properties_hr", 1, hr == DS_OK);
    xt_chk_u32("tone.default_count", 2, props.dwMixBinCount);
    xt_chk("tone.default_volume", -600, props.MixBinVolumePairs[0].lVolume);
    xt_chk("tone.default_volume_right", -600, props.MixBinVolumePairs[1].lVolume);

    // The process recorder creates the request only in a private title
    // directory. Standalone runs retain the ordinary attachment delay.
    if(marker_exists("T:\\tone.wait"))
    {
        unsigned tries = 0;
        while(tries < 360 && !marker_exists("T:\\tone.ready"))
        {
            Sleep(50);
            ++tries;
        }
        xt_emit(tries < 360 ? "#capture ready" : "#capture timeout");
    }
    else
    {
        Sleep(2500);
    }

    // As created: the sine at its own frequency and level.
    sound(pBuffer);

    hr = IDirectSoundBuffer_SetPitch(pBuffer, pitchUp);
    xt_chk("tone.pitch_up_hr", 1, hr == DS_OK);
    xt_chk("tone.pitch_up_reported", pitchUp, reported_pitch(pBuffer));
    sound(pBuffer);

    hr = IDirectSoundBuffer_SetPitch(pBuffer, pitchDown);
    xt_chk("tone.pitch_down_hr", 1, hr == DS_OK);
    xt_chk("tone.pitch_down_reported", pitchDown, reported_pitch(pBuffer));
    sound(pBuffer);

    // Back to the format's pitch; -20 dB on both mixbins.
    hr = IDirectSoundBuffer_SetPitch(pBuffer, pitchDefault);
    xt_chk("tone.pitch_restored_hr", 1, hr == DS_OK);
    DSMIXBINS bothQuiet = { 2, const_cast<DSMIXBINVOLUMEPAIR*>(g_bothQuiet) };
    hr = IDirectSoundBuffer_SetMixBinVolumes(pBuffer, &bothQuiet);
    xt_chk("tone.mixbin_quiet_hr", 1, hr == DS_OK);
    sound(pBuffer);

    // The assignment alone decides where the voice is heard.
    DSMIXBINS left = { 1, const_cast<DSMIXBINVOLUMEPAIR*>(g_left) };
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &left);
    xt_chk("tone.left_hr", 1, hr == DS_OK);
    sound(pBuffer);

    DSMIXBINS right = { 1, const_cast<DSMIXBINVOLUMEPAIR*>(g_right) };
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &right);
    xt_chk("tone.right_hr", 1, hr == DS_OK);
    sound(pBuffer);

    // SetVolume attenuates the whole voice, on top of the mixbin volumes.
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, NULL);
    xt_chk("tone.default_mixbins_hr", 1, hr == DS_OK);
    hr = IDirectSoundBuffer_SetVolume(pBuffer, -1000);
    xt_chk("tone.voice_volume_hr", 1, hr == DS_OK);
    sound(pBuffer);

    // No mixbin: the voice plays, and nothing is heard (no table for it).
    hr = IDirectSoundBuffer_SetVolume(pBuffer, 0);
    xt_chk("tone.volume_restored_hr", 1, hr == DS_OK);
    DSMIXBINS none = { 0, NULL };
    hr = IDirectSoundBuffer_SetMixBins(pBuffer, &none);
    xt_chk("tone.no_mixbins_hr", 1, hr == DS_OK);
    sound(pBuffer);

    xt_chk("tone.buffer_release_hr", 1, SUCCEEDED(IDirectSoundBuffer_Release(pBuffer)));

    // The same voice settings on a 44100 Hz stereo stream.
    for(DWORD i = 0; i < PACKETS; ++i)
    {
        fill_sine(g_packets[i], PACKET_FRAMES, 2, 44100);
    }
    zero_format(&format, 2, 44100);
    DSSTREAMDESC descriptor;
    ZeroMemory(&descriptor, sizeof(descriptor));
    descriptor.dwMaxAttachedPackets = PACKETS;
    descriptor.lpwfxFormat = &format;
    descriptor.lpfnCallback = stream_callback;

    LPDIRECTSOUNDSTREAM pStream = NULL;
    hr = DirectSoundCreateStream(&descriptor, &pStream);
    xt_chk("tone.stream_created", 1, SUCCEEDED(hr) && pStream != NULL);
    if(FAILED(hr) || pStream == NULL)
    {
        pDS->Release();
        xt_end_and_exit();
    }

    stream_sound(pStream);
    xt_chk_u32("tone.stream_packet_played", (DWORD)XMEDIAPACKET_STATUS_SUCCESS, g_status[0]);

    const LONG streamPitchDown = XAudioCalculatePitch(22050);
    hr = IDirectSoundStream_SetPitch(pStream, streamPitchDown);
    xt_chk("tone.stream_pitch_hr", 1, hr == DS_OK);
    stream_sound(pStream);

    hr = IDirectSoundStream_SetPitch(pStream, XAudioCalculatePitch(44100));
    xt_chk("tone.stream_pitch_restored_hr", 1, hr == DS_OK);
    hr = IDirectSoundStream_SetVolume(pStream, -2000);
    xt_chk("tone.stream_volume_hr", 1, hr == DS_OK);
    stream_sound(pStream);

    // XACT creates a PCM stream, then selects the wave bank entry's format.
    // Zero nibbles at step index zero hold the predictor for all 64 frames.
    // Eight blocks per cycle at 48 kHz give a 93.75 Hz staircase sine.
    XBOXADPCMWAVEFORMAT adpcm;
    ZeroMemory(&adpcm, sizeof(adpcm));
    adpcm.wfx.wFormatTag = WAVE_FORMAT_XBOX_ADPCM;
    adpcm.wfx.nChannels = 2;
    adpcm.wfx.nSamplesPerSec = 48000;
    adpcm.wfx.nBlockAlign = 72;
    adpcm.wfx.nAvgBytesPerSec = 54000;
    adpcm.wfx.wBitsPerSample = 4;
    adpcm.wfx.cbSize = sizeof(WORD);
    adpcm.wSamplesPerBlock = 64;
    hr = IDirectSoundStream_Pause(pStream, DSSTREAMPAUSE_PAUSE);
    xt_chk("tone.adpcm_pause", 1, hr == DS_OK);
    hr = IDirectSoundStream_SetFormat(pStream, &adpcm.wfx);
    xt_chk("tone.adpcm_format", 1, hr == DS_OK);
    XMEDIAINFO info;
    ZeroMemory(&info, sizeof(info));
    hr = pStream->GetInfo(&info);
    xt_chk("tone.adpcm_block_size", 1, SUCCEEDED(hr) && info.dwInputSize == 72);
    static SHORT blocks[320][36];
    for(DWORD block = 0; block < 320; ++block)
    {
        const SHORT sample = (SHORT)(16384.0 * sin(2.0 * 3.14159265358979323846 * block / 8.0));
        blocks[block][0] = blocks[block][2] = sample;
    }
    IDirectSoundStream_SetVolume(pStream, 0);
    DWORD completed = 0;
    XMEDIAPACKET packet;
    ZeroMemory(&packet, sizeof(packet));
    packet.pvBuffer = blocks;
    packet.dwMaxSize = sizeof(blocks);
    packet.pdwCompletedSize = &completed;
    packet.pdwStatus = &g_status[0];
    hr = IDirectSoundStream_Process(pStream, &packet, NULL);
    xt_chk("tone.adpcm_accepted", 1, SUCCEEDED(hr));
    DWORD status = 0;
    hr = pStream->GetStatus(&status);
    xt_chk("tone.adpcm_still_paused", 1, SUCCEEDED(hr) && (status & DSSTREAMSTATUS_PAUSED) != 0);
    hr = IDirectSoundStream_Pause(pStream, DSSTREAMPAUSE_RESUME);
    xt_chk("tone.adpcm_resume", 1, hr == DS_OK);
    pump(650);
    xt_chk_u32("tone.adpcm_completed", sizeof(blocks), completed);
    xt_chk_u32("tone.adpcm_status", (DWORD)XMEDIAPACKET_STATUS_SUCCESS, g_status[0]);
    IDirectSoundStream_Flush(pStream);

    xt_chk("tone.stream_release_hr", 1, SUCCEEDED(IDirectSoundStream_Release(pStream)));

    // A one-shot cue in the middle of an ADPCM bank. Starting at byte zero
    // gives silence. Running past the cue leaves the voice playing.
    static BYTE bank[4 * sizeof(blocks)];
    const DWORD cueStart = 2 * sizeof(blocks);
    memcpy(bank + cueStart, blocks, sizeof(blocks));
    dsbd.lpwfxFormat = &adpcm.wfx;
    dsbd.dwBufferBytes = 0;
    pBuffer = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuffer, NULL);
    xt_chk("tone.bank_created", 1, SUCCEEDED(hr) && pBuffer != NULL);
    if(SUCCEEDED(hr) && pBuffer != NULL)
    {
        hr = IDirectSoundBuffer_SetBufferData(pBuffer, bank, sizeof(bank));
        xt_chk("tone.bank_data", 1, SUCCEEDED(hr));
        hr = IDirectSoundBuffer_SetPlayRegion(pBuffer, cueStart, sizeof(blocks));
        xt_chk("tone.region_selected", 1, SUCCEEDED(hr));
        // A rejected range must leave the selected cue intact.
        hr = IDirectSoundBuffer_SetPlayRegion(pBuffer, 1, sizeof(blocks));
        xt_chk("tone.region_unaligned", 1, FAILED(hr));
        hr = IDirectSoundBuffer_SetPlayRegion(pBuffer, cueStart, sizeof(bank));
        xt_chk("tone.region_overrun", 1, FAILED(hr));
        hr = IDirectSoundBuffer_SetCurrentPosition(pBuffer, 0);
        xt_chk("tone.region_rewind", 1, SUCCEEDED(hr));
        hr = IDirectSoundBuffer_Play(pBuffer, 0, 0, 0);
        xt_chk("tone.region_play", 1, SUCCEEDED(hr));
        pump(650);
        hr = IDirectSoundBuffer_GetStatus(pBuffer, &status);
        xt_chk("tone.region_finished", 1, SUCCEEDED(hr) && (status & DSBSTATUS_PLAYING) == 0);
        IDirectSoundBuffer_Stop(pBuffer);
        hr = IDirectSoundBuffer_SetPlayRegion(pBuffer, 0, 0);
        xt_chk("tone.region_reset", 1, SUCCEEDED(hr));
        hr = IDirectSoundBuffer_SetCurrentPosition(pBuffer, cueStart);
        xt_chk("tone.bank_seek_restored", 1, SUCCEEDED(hr));
        DWORD cursor = 0;
        hr = IDirectSoundBuffer_GetCurrentPosition(pBuffer, &cursor, NULL);
        xt_chk("tone.bank_cursor_restored", 1, SUCCEEDED(hr) && cursor == cueStart);

        // Repeat just the last cycle of the cue. Ignoring the loop points
        // would play one cycle and then the silent part of the bank.
        const DWORD cycleBytes = 8 * adpcm.wfx.nBlockAlign;
        const DWORD loop = cueStart + sizeof(blocks) - cycleBytes;
        xt_chk("tone.loop", DS_OK, IDirectSoundBuffer_SetLoopRegion(pBuffer, loop, cycleBytes));
        xt_chk("tone.loop_short_block", 1, FAILED(IDirectSoundBuffer_SetLoopRegion(pBuffer, loop, cycleBytes - 1)));
        xt_chk("tone.loop_unaligned", 1, FAILED(IDirectSoundBuffer_SetLoopRegion(pBuffer, loop + 1, cycleBytes)));
        xt_chk("tone.loop_seek", DS_OK, IDirectSoundBuffer_SetCurrentPosition(pBuffer, loop));
        sound(pBuffer);
        hr = IDirectSoundBuffer_GetCurrentPosition(pBuffer, &cursor, NULL);
        xt_chk("tone.loop_cursor", 1, SUCCEEDED(hr) && cursor >= loop && cursor < loop + cycleBytes);
        IDirectSoundBuffer_Release(pBuffer);
    }
    pDS->Release();
    xt_end_and_exit();
}
