// Audible XACT sound-source pitch: 1000, 2000 and 500 Hz through one PCM cue.

#include "xdk_xtrace.h"
#include "probe_banks.h"
#include <xact.h>

static void pump(IXACTEngine* engine, DWORD milliseconds)
{
    for(DWORD elapsed = 0; elapsed < milliseconds; elapsed += 10)
    {
        XACTEngineDoWork();
        Sleep(10);
    }
}

static void sound(IXACTEngine* engine, IXACTSoundBank* bank, DWORD cue_index,
                  IXACTSoundSource* source, LONG pitch, const char* name)
{
    xt_chk(name, S_OK, IXACTSoundSource_SetPitch(source, pitch));
    IXACTSoundCue* cue = NULL;
    const HRESULT result = IXACTSoundBank_Play(bank, cue_index, source, 0, &cue);
    xt_emitf("EV   xact.play pitch=%d hr=%08X cue=%p", pitch, result, cue);
    xt_chk(name, 1, SUCCEEDED(result) && cue != NULL);
    pump(engine, 400);
    IXACTSoundSource_StopSoundCues(source);
    pump(engine, 400);
}

void __cdecl main()
{
    xt_begin("xact_pitch");

    XACT_RUNTIME_PARAMETERS params;
    ZeroMemory(&params, sizeof(params));
    params.dwMax2DHwVoices = 64;
    params.dwMax3DHwVoices = 32;
    params.dwMaxConcurrentStreams = 4;
    params.dwMaxNotifications = 8;

    IXACTEngine* engine = NULL;
    HRESULT result = XACTEngineCreate(&params, &engine);
    xt_chk("xact.pitch_engine", 1, SUCCEEDED(result) && engine != NULL);
    if(FAILED(result) || engine == NULL)
    {
        xt_end_and_exit();
    }

    IXACTWaveBank* wave_bank = NULL;
    result = IXACTEngine_RegisterWaveBank(
        engine, (PVOID)g_ProbeWaveBank, sizeof(g_ProbeWaveBank), &wave_bank);
    IXACTSoundBank* sound_bank = NULL;
    result = IXACTEngine_CreateSoundBank(
        engine, (PVOID)g_ProbeSoundBank, sizeof(g_ProbeSoundBank), &sound_bank);
    IXACTSoundSource* source = NULL;
    result = IXACTEngine_CreateSoundSource(engine, XACT_FLAG_SOUNDSOURCE_2D, &source);
    DWORD cue_index = XACT_SOUNDCUE_INDEX_UNUSED;
    result = IXACTSoundBank_GetSoundCueIndexFromFriendlyName(
        sound_bank, "ProbeCue", &cue_index);
    xt_chk("xact.pitch_setup", 1,
           SUCCEEDED(result) && cue_index == 0 && wave_bank != NULL &&
               sound_bank != NULL && source != NULL);
    if(wave_bank == NULL || sound_bank == NULL || source == NULL || cue_index != 0)
    {
        IXACTEngine_Release(engine);
        xt_end_and_exit();
    }

    sound(engine, sound_bank, cue_index, source, 0, "xact.pitch_1000");
    sound(engine, sound_bank, cue_index, source, 4096, "xact.pitch_2000");
    sound(engine, sound_bank, cue_index, source, -4096, "xact.pitch_500");

    IXACTSoundSource_Release(source);
    IXACTSoundBank_Release(sound_bank);
    IXACTEngine_UnRegisterWaveBank(engine, wave_bank);
    IXACTEngine_Release(engine);
    xt_end_and_exit();
}
