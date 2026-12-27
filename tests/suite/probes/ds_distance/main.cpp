#include "xdk_xtrace.h"
#include <math.h>

static short samples[4800];

static void playTone(LPDIRECTSOUNDBUFFER buffer)
{
    xt_chk("distance.play", DS_OK, IDirectSoundBuffer_Play(buffer, 0, 0, DSBPLAY_LOOPING));
    Sleep(450);
    xt_chk("distance.stop", DS_OK, IDirectSoundBuffer_Stop(buffer));
    Sleep(350);
}

void __cdecl main()
{
    xt_begin("ds_distance");
    // 4627 redirects the internal method called by the public commit thunk.
    const unsigned char* commit = (const unsigned char*)IDirectSound_CommitDeferredSettings;
    const int hooked = xt_is_hle_patched((const void*)DirectSoundCreate) &&
                       xt_is_hle_patched((const void*)IDirectSound_CreateSoundBuffer) &&
                       xt_is_hle_patched((const void*)IDirectSound_SetPosition) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetBufferData) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMinDistance) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetMaxDistance) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetPosition) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetRolloffFactor) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_SetVolume) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_Play) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_Stop) &&
                       xt_is_hle_patched((const void*)IDirectSoundBuffer_Release) &&
                       (xt_is_hle_patched(commit) ||
                        (commit[16] == 0xE8 && xt_is_hle_patched((const void*)xt_jump_target(commit + 16))));
    xt_chk("distance.hooks", 1, hooked);
    if(!hooked)
    {
        xt_end_and_exit();
    }

    LPDIRECTSOUND device = NULL;
    HRESULT hr = DirectSoundCreate(NULL, &device, NULL);
    xt_chk("distance.device", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || !device)
    {
        xt_end_and_exit();
    }

    WAVEFORMATEX format = { WAVE_FORMAT_PCM, 1, 48000, 96000, 2, 16, 0 };
    DSBUFFERDESC desc = { 0 };
    desc.dwSize = sizeof(desc);
    desc.dwFlags = DSBCAPS_CTRL3D;
    desc.dwBufferBytes = sizeof(samples);
    desc.lpwfxFormat = &format;
    LPDIRECTSOUNDBUFFER buffer = NULL;
    hr = IDirectSound_CreateSoundBuffer(device, &desc, &buffer, NULL);
    xt_chk("distance.buffer", 1, SUCCEEDED(hr) && buffer != NULL);
    if(FAILED(hr) || !buffer)
    {
        xt_end_and_exit();
    }

    for(unsigned i = 0; i < 4800; ++i)
    {
        samples[i] = (short)(8192 * sin(6.283185307179586 * i / 48));
    }
    xt_chk("distance.data", DS_OK, IDirectSoundBuffer_SetBufferData(buffer, samples, sizeof(samples)));
    Sleep(700);
    playTone(buffer);

    // Activating a stopped 3D voice applies its pending source settings.
    // A later device commit must not be needed to attenuate the attack.
    xt_chk("distance.min", DS_OK, IDirectSoundBuffer_SetMinDistance(buffer, 2, DS3D_DEFERRED));
    xt_chk("distance.max", DS_OK, IDirectSoundBuffer_SetMaxDistance(buffer, 20, DS3D_DEFERRED));
    xt_chk("distance.rolloff", DS_OK, IDirectSoundBuffer_SetRolloffFactor(buffer, 1, DS3D_DEFERRED));
    xt_chk("distance.start", DS_OK, IDirectSoundBuffer_SetPosition(buffer, 0, 0, 40, DS3D_DEFERRED));
    playTone(buffer);

    // Move both together. The same separation must give the same level.
    xt_chk("distance.listener", DS_OK, IDirectSound_SetPosition(device, 5, 0, 0, DS3D_DEFERRED));
    xt_chk("distance.source", DS_OK, IDirectSoundBuffer_SetPosition(buffer, 5, 0, 40, DS3D_DEFERRED));
    xt_chk("distance.commit", DS_OK, IDirectSound_CommitDeferredSettings(device));
    playTone(buffer);
    xt_chk("distance.move", DS_OK, IDirectSound_SetPosition(device, 5, 0, 39, DS3D_IMMEDIATE));
    xt_chk("distance.volume", DS_OK, IDirectSoundBuffer_SetVolume(buffer, -1000));
    playTone(buffer);
    IDirectSoundBuffer_Release(buffer);
    xt_end_and_exit();
}
