// ds_buffer -- end-to-end DSOUND HLE static-buffer path on the HOST audio
// device: DirectSoundCreate -> CreateSoundBuffer -> SetBufferData (the
// title's PCM actually reaches the host buffer) -> Play (looping) -> the
// play cursor advances in real time -> Stop.
//
// Every call below runs genuine XDK 5849 dsound.lib code until the HLE patch
// (direct or XRef-chained signature) redirects it to the host implementation.
// The buffer methods are the XRef-chained hooks (IDirectSoundBuffer_* thin
// wrappers discriminated by their CDirectSoundBuffer/CMcpxBuffer callees).
#include "xdk_xtrace.h"

#define BUF_BYTES 32768u

static short g_pcm[BUF_BYTES / 2];

void __cdecl main()
{
    xt_begin("ds_buffer");

    LPDIRECTSOUND pDS = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &pDS, NULL);
    xt_chk("ds.create_hr", 1, SUCCEEDED(hr) && pDS != NULL);
    if(FAILED(hr) || pDS == NULL)
        xt_end_and_exit();

    const int listenerHook = xt_is_hle_patched((const void*)IDirectSound_SetAllParameters);
    xt_chk("ds.listener_hook", 1, listenerHook);
    if(listenerHook)
    {
        hr = IDirectSound_SetAllParameters(pDS, &DirectSoundDefault3DListener, DS3D_DEFERRED);
        xt_chk("ds.listener_deferred", DS_OK, hr);
    }

    // 22050 Hz 16-bit mono PCM, a 440 Hz-ish square wave.
    WAVEFORMATEX wfx;
    ZeroMemory(&wfx, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 22050;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = 22050 * 2;

    DSBUFFERDESC dsbd;
    ZeroMemory(&dsbd, sizeof(dsbd));
    dsbd.dwSize = sizeof(dsbd);
    dsbd.dwFlags = 0;
    dsbd.dwBufferBytes = BUF_BYTES;
    dsbd.lpwfxFormat = &wfx;

    LPDIRECTSOUNDBUFFER pBuf = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &dsbd, &pBuf, NULL);
    xt_chk("ds.buffer_ok", 1, SUCCEEDED(hr) && pBuf != NULL);
    if(FAILED(hr) || pBuf == NULL)
        xt_end_and_exit();

    const int effectHooks = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetEG) &&
                            xt_is_hle_patched((const void*)IDirectSoundBuffer_SetFilter);
    xt_chk("ds.effect_hooks", 1, effectHooks);
    if(effectHooks)
    {
        DSENVELOPEDESC envelope = { 0 };
        DSFILTERDESC filter = { 0 };
        xt_chk("ds.envelope", DS_OK, IDirectSoundBuffer_SetEG(pBuf, &envelope));
        xt_chk("ds.filter", DS_OK, IDirectSoundBuffer_SetFilter(pBuf, &filter));
    }

    const int sourceHook = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetI3DL2Source);
    xt_chk("ds.source_hook", 1, sourceHook);
    if(sourceHook)
    {
        xt_chk("ds.source_deferred", DS_OK, IDirectSoundBuffer_SetI3DL2Source(
            pBuf, &DirectSoundDefaultI3DL2Buffer, DS3D_DEFERRED));
    }
    const int modeHook = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMode);
    xt_chk("ds.mode_hook", 1, modeHook);
    if(modeHook)
    {
        xt_chk("ds.mode_deferred", DS_OK, IDirectSoundBuffer_SetMode(pBuf, DS3DMODE_NORMAL, DS3D_DEFERRED));
    }

    const int spatialHooks = xt_is_hle_patched((const void*)IDirectSoundBuffer_SetConeAngles) &&
                             xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMinDistance) &&
                             xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMaxDistance) &&
                             xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPosition);
    xt_chk("ds.spatial_hooks", 1, spatialHooks);
    if(spatialHooks)
    {
        xt_chk("ds.cone", DS_OK, IDirectSoundBuffer_SetConeAngles(pBuf, 360, 360, DS3D_DEFERRED));
        xt_chk("ds.min_distance", DS_OK, IDirectSoundBuffer_SetMinDistance(pBuf, 1, DS3D_DEFERRED));
        xt_chk("ds.max_distance", DS_OK, IDirectSoundBuffer_SetMaxDistance(pBuf, 100, DS3D_DEFERRED));
        xt_chk("ds.position", DS_OK, IDirectSoundBuffer_SetPosition(pBuf, 1, 2, 3, DS3D_DEFERRED));
    }

    for(int i = 0; i < (int)(BUF_BYTES / 2); i++)
        g_pcm[i] = ((i / 25) & 1) ? 6000 : -6000;

    xt_chk("ds.setdata_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetBufferData(pBuf, g_pcm, BUF_BYTES)));
    xt_chk("ds.setvolume_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_SetVolume(pBuf, 0)));

    xt_chk("ds.play_hr", 1,
           SUCCEEDED(IDirectSoundBuffer_Play(pBuf, 0, 0, DSBPLAY_LOOPING)));

    Sleep(250);
    DWORD play1 = 0xFFFFFFFF, write1 = 0;
    hr = IDirectSoundBuffer_GetCurrentPosition(pBuf, &play1, &write1);
    xt_chk("ds.pos1_hr", 1, SUCCEEDED(hr));
    xt_emitf("EV   ds.pos1 play=%u write=%u", play1, write1);
    // ~250 ms at 44100 bytes/s should be well inside the 32 KiB loop and
    // clearly nonzero.
    xt_chk("ds.pos_advanced", 1, play1 != 0 && play1 != 0xFFFFFFFF);

    Sleep(150);
    DWORD play2 = play1, write2 = 0;
    IDirectSoundBuffer_GetCurrentPosition(pBuf, &play2, &write2);
    xt_emitf("EV   ds.pos2 play=%u write=%u", play2, write2);
    xt_chk("ds.pos_moving", 1, play2 != play1);

    xt_chk("ds.stop_hr", 1, SUCCEEDED(IDirectSoundBuffer_Stop(pBuf)));

    if(!xt_is_hle_patched((const void*)IDirectSoundBuffer_SetLoopRegion) ||
       !xt_is_hle_patched((const void*)IDirectSoundBuffer_SetCurrentPosition) ||
       !xt_is_hle_patched((const void*)IDirectSoundBuffer_GetVoiceProperties) || !spatialHooks)
    {
        xt_chk("ds.loop_and_3d_hooks", 1, 0);
        xt_end_and_exit();
    }
    xt_chk("ds.loop", DS_OK, IDirectSoundBuffer_SetLoopRegion(pBuf, 6, 1024));
    xt_chk("ds.loop_overrun", 1, FAILED(IDirectSoundBuffer_SetLoopRegion(pBuf, 6, BUF_BYTES)));
    xt_chk("ds.loop_seek", DS_OK, IDirectSoundBuffer_SetCurrentPosition(pBuf, 0));
    xt_chk("ds.loop_play", DS_OK, IDirectSoundBuffer_Play(pBuf, 0, 0, DSBPLAY_LOOPING));
    Sleep(200);
    hr = IDirectSoundBuffer_GetCurrentPosition(pBuf, &play1, &write1);
    xt_chk("ds.loop_cursors", 1, SUCCEEDED(hr) && play1 >= 6 && play1 < 1030 && write1 >= 6 && write1 < 1030);
    IDirectSoundBuffer_Stop(pBuf);

    // At ten times minimum distance, the default rolloff costs 20 dB.
    // Moving the listener to the source removes that attenuation.
    DSBUFFERDESC spatial = dsbd;
    spatial.dwFlags = DSBCAPS_CTRL3D;
    LPDIRECTSOUNDBUFFER voice = NULL;
    hr = IDirectSound_CreateSoundBuffer(pDS, &spatial, &voice, NULL);
    xt_chk("ds.spatial_voice", 1, SUCCEEDED(hr) && voice && listenerHook);
    if(FAILED(hr) || !voice || !listenerHook)
    {
        xt_end_and_exit();
    }
    xt_chk("ds.spatial_min", DS_OK, IDirectSoundBuffer_SetMinDistance(voice, 2, DS3D_DEFERRED));
    xt_chk("ds.spatial_max", DS_OK, IDirectSoundBuffer_SetMaxDistance(voice, 20, DS3D_DEFERRED));
    xt_chk("ds.spatial_position", DS_OK, IDirectSoundBuffer_SetPosition(voice, 40, 0, 0, DS3D_IMMEDIATE));
    DSVOICEPROPS props = { 0 };
    xt_chk("ds.spatial_far_read", DS_OK, IDirectSoundBuffer_GetVoiceProperties(voice, &props));
    xt_chk("ds.spatial_far", -2000, props.l3DDistanceVolume);
    DS3DLISTENER listener = DirectSoundDefault3DListener;
    listener.vPosition.x = 40;
    xt_chk("ds.listener_pending", DS_OK, IDirectSound_SetAllParameters(pDS, &listener, DS3D_DEFERRED));
    xt_chk("ds.spatial_pending_read", DS_OK, IDirectSoundBuffer_GetVoiceProperties(voice, &props));
    xt_chk("ds.spatial_pending", -2000, props.l3DDistanceVolume);
    xt_chk("ds.listener_move", DS_OK, IDirectSound_SetAllParameters(pDS, &listener, DS3D_IMMEDIATE));
    xt_chk("ds.spatial_near_read", DS_OK, IDirectSoundBuffer_GetVoiceProperties(voice, &props));
    xt_chk("ds.spatial_near", 0, props.l3DDistanceVolume);
    listener.dwSize = 0;
    xt_chk("ds.listener_size", 1, FAILED(IDirectSound_SetAllParameters(pDS, &listener, DS3D_IMMEDIATE)));

    // A PCM bank can be bound before the title selects the voice format.
    // Seek and playback positions are relative to the selected region.
    if(!xt_is_hle_patched((const void*)IDirectSoundBuffer_SetFormat) ||
       !xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPlayRegion) ||
       !xt_is_hle_patched((const void*)IDirectSoundBuffer_SetCurrentPosition))
    {
        xt_chk("ds.region_hooks", 1, 0);
        xt_end_and_exit();
    }
    wfx.nChannels = 2;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 22050 * 4;
    xt_chk("ds.stereo", 1, SUCCEEDED(IDirectSoundBuffer_SetFormat(pBuf, &wfx)));
    const DWORD region = 4096;
    xt_chk("ds.region", 1, SUCCEEDED(IDirectSoundBuffer_SetPlayRegion(pBuf, 8192, region)));
    xt_chk("ds.region_overrun", 1, FAILED(IDirectSoundBuffer_SetPlayRegion(pBuf, BUF_BYTES - 4, region)));
    xt_chk("ds.region_seek", 1, FAILED(IDirectSoundBuffer_SetCurrentPosition(pBuf, region + 4)));
    xt_chk("ds.region_loop", 1, SUCCEEDED(IDirectSoundBuffer_Play(pBuf, 0, 0, DSBPLAY_LOOPING)));
    Sleep(150);
    hr = IDirectSoundBuffer_GetCurrentPosition(pBuf, &play1, &write1);
    xt_chk("ds.region_cursors", 1, SUCCEEDED(hr) && play1 < region && write1 < region);
    IDirectSoundBuffer_Stop(pBuf);
    xt_chk("ds.bank_reset", 1, SUCCEEDED(IDirectSoundBuffer_SetPlayRegion(pBuf, 0, 0)));
    xt_chk("ds.bank_seek", 1, SUCCEEDED(IDirectSoundBuffer_SetCurrentPosition(pBuf, 8192)));

    xt_end_and_exit();
}
