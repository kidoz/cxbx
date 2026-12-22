// ds_mixin_buffer -- verification that a DSBCAPS_MIXIN buffer can be created
// and used. A mixin buffer is a submix destination: per the XDK it is
// created with no format, no bytes and its output mixbins, and other buffers
// route into it with SetOutputBuffer. The HLE forwarded the format-less
// descriptor to host DirectSound, which rejected it with E_INVALIDARG (Arx
// Fatalis creates 15 such buffers when its sound engine starts and retries
// two per menu frame afterwards).
//
// Every call below runs genuine XDK 5849 dsound.lib code until the HLE patch
// redirects it to the host implementation.
#include "xdk_xtrace.h"

#define PCM_BYTES 32768u

static short g_pcm[PCM_BYTES / 2];

void __cdecl main()
{
    xt_begin("ds_mixin_buffer");

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("ds.create_hr", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
        xt_end_and_exit();

    // The submix destination: no format, no bytes, one output mixbin.
    DSMIXBINVOLUMEPAIR mixBinPair;
    mixBinPair.dwMixBin = DSMIXBIN_FRONT_LEFT;
    mixBinPair.lVolume = 0;
    DSMIXBINS mixBins;
    mixBins.dwMixBinCount = 1;
    mixBins.lpMixBinVolumePairs = &mixBinPair;

    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = DSBCAPS_MIXIN;
    dsbd.dwBufferBytes = 0;
    dsbd.lpwfxFormat = NULL;
    dsbd.lpMixBins = &mixBins;
    dsbd.dwInputMixBin = 0;

    LPDIRECTSOUNDBUFFER pMix = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pMix, NULL);
    xt_chk("ds.mixin_ok", 1, SUCCEEDED(hr) && pMix != NULL);
    if(FAILED(hr) || pMix == NULL)
        xt_end_and_exit();

    xt_chk("ds.mixin_volume_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetVolume(pMix, -600)));
    xt_chk("ds.mixin_stop_hr", 1, SUCCEEDED(IDirectSoundBuffer_Stop(pMix)));

    // A plain 22050 Hz 16-bit mono source, as in ds_buffer.
    WAVEFORMATEX wfx;
    ZeroMemory(&wfx, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 22050;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = 22050 * 2;

    DSBUFFERDESC srcbd;
    ZeroMemory(&srcbd, sizeof(srcbd));
    srcbd.dwSize = sizeof(srcbd);
    srcbd.dwFlags = 0;
    srcbd.dwBufferBytes = PCM_BYTES;
    srcbd.lpwfxFormat = &wfx;

    LPDIRECTSOUNDBUFFER pSource = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &srcbd, &pSource, NULL);
    xt_chk("ds.source_ok", 1, SUCCEEDED(hr) && pSource != NULL);
    if(FAILED(hr) || pSource == NULL)
        xt_end_and_exit();

    for(int i = 0; i < (int)(PCM_BYTES / 2); i++)
        g_pcm[i] = ((i / 25) & 1) ? 6000 : -6000;

    xt_chk("ds.setdata_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetBufferData(pSource, g_pcm, PCM_BYTES)));

    // Routing into the submix, playing, and unrouting again.
    xt_chk("ds.output_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetOutputBuffer(pSource, pMix)));
    xt_chk("ds.play_hr", 1, SUCCEEDED(IDirectSoundBuffer_Play(pSource, 0, 0, 0)));
    xt_chk("ds.stop_hr", 1, SUCCEEDED(IDirectSoundBuffer_Stop(pSource)));
    xt_chk("ds.output_reset_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetOutputBuffer(pSource, NULL)));

    // Rebind a stopped source, then verify the playback state across the route change.
    xt_chk("ds.output_rebind", 1,
           SUCCEEDED(IDirectSoundBuffer_SetOutputBuffer(pSource, pMix)));
    xt_chk("ds.replay_loop", 1,
           SUCCEEDED(IDirectSoundBuffer_Play(pSource, 0, 0, DSBPLAY_LOOPING)));
    DWORD status = 0;
    const DWORD playing = DSBSTATUS_PLAYING | DSBSTATUS_LOOPING;
    xt_chk("ds.routed_loop_active", 1,
           SUCCEEDED(IDirectSoundBuffer_GetStatus(pSource, &status)) &&
               (status & playing) == playing);
    xt_chk("ds.routed_stop", 1, SUCCEEDED(IDirectSoundBuffer_Stop(pSource)));
    xt_chk("ds.unroute_again", 1,
           SUCCEEDED(IDirectSoundBuffer_SetOutputBuffer(pSource, NULL)));
    xt_chk("ds.unrouted_stopped", 1,
           SUCCEEDED(IDirectSoundBuffer_GetStatus(pSource, &status)) && !(status & playing));

    xt_chk("ds.source_release_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_Release(pSource)));
    xt_chk("ds.mixin_release_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_Release(pMix)));

    xt_end_and_exit();
}
