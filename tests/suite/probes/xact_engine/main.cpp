// XACT 5849 engine creation, reference counting, work, and teardown.

#include "xdk_xtrace.h"
#include <xact.h>

void __cdecl main()
{
    xt_begin("xact_engine");

    const int create_patched = xt_is_hle_patched((const void*)XACTEngineCreate);
    const int addref_patched =
        xt_is_hle_patched((const void*)IXACTEngine_AddRef);
    const int release_patched =
        xt_is_hle_patched((const void*)IXACTEngine_Release);
    const int work_patched =
        xt_is_hle_patched((const void*)XACTEngineDoWork);
    xt_chk("xact.engine_create_hle", 1, create_patched);
    xt_chk("xact.engine_addref_hle", 1, addref_patched);
    xt_chk("xact.engine_release_hle", 1, release_patched);
    xt_chk("xact.engine_work_hle", 1, work_patched);
    if(!create_patched || !addref_patched || !release_patched || !work_patched)
    {
        xt_emit("NOTE XACTENG 1.0.5849 engine lifecycle is not fully HLE-patched");
        xt_end_and_exit();
    }

    XACT_RUNTIME_PARAMETERS params;
    ZeroMemory(&params, sizeof(params));
    params.dwMax2DHwVoices = 64;
    params.dwMax3DHwVoices = 32;
    params.dwMaxConcurrentStreams = 4;

    IXACTEngine* engine = NULL;
    HRESULT result = XACTEngineCreate(&params, &engine);
    xt_chk("xact.engine_create_ok", 1, SUCCEEDED(result) && engine != NULL);
    if(FAILED(result) || engine == NULL)
    {
        xt_end_and_exit();
    }

    xt_chk_u32("xact.engine_addref_count", 2, IXACTEngine_AddRef(engine));
    // These engine wrappers share their instruction bytes except for the
    // target of a relative call. Both must resolve in the same image.
    const int source_patched = xt_is_hle_patched((const void*)IXACTEngine_CreateSoundSource);
    const int volume_patched = xt_is_hle_patched((const void*)IXACTEngine_SetMasterVolume);
    xt_chk("xact.master_volume_hle", 1, volume_patched);
    if(volume_patched)
    {
        xt_chk("xact.master_volume", 1, SUCCEEDED(IXACTEngine_SetMasterVolume(
            engine, XACT_CATEGORY_INDEX_UNUSED, -600)));
    }
    const int notify_patched = xt_is_hle_patched((const void*)IXACTEngine_GetNotification);
    const int bins_patched = xt_is_hle_patched((const void*)IXACTSoundSource_SetMixBins);
    const int volumes_patched = xt_is_hle_patched((const void*)IXACTSoundSource_SetMixBinVolumes);
    const int stop_patched = xt_is_hle_patched((const void*)IXACTSoundSource_StopSoundCues);
    const int refs_patched = xt_is_hle_patched((const void*)IXACTSoundSource_AddRef) &&
                             xt_is_hle_patched((const void*)IXACTSoundSource_Release);
    xt_chk("xact.source_create_hle", 1, source_patched);
    xt_chk("xact.notify_get_hle", 1, notify_patched);
    xt_chk("xact.source_bins_hle", 1, bins_patched);
    xt_chk("xact.source_volumes_hle", 1, volumes_patched);
    xt_chk("xact.source_stop_hle", 1, stop_patched);
    xt_chk("xact.source_refs_hle", 1, refs_patched);
    if(source_patched && notify_patched && bins_patched && volumes_patched && stop_patched && refs_patched)
    {
        IXACTSoundSource* source = NULL;
        result = IXACTEngine_CreateSoundSource(engine, XACT_FLAG_SOUNDSOURCE_2D, &source);
        xt_chk("xact.source_created", 1, SUCCEEDED(result) && source != NULL);
        if(SUCCEEDED(result) && source != NULL)
        {
            DSMIXBINVOLUMEPAIR pairs[2] = { { DSMIXBIN_FRONT_LEFT, 0 }, { DSMIXBIN_FRONT_RIGHT, 0 } };
            DSMIXBINS bins = { 2, pairs };
            xt_chk("xact.source_bins", 1, SUCCEEDED(IXACTSoundSource_SetMixBins(source, &bins)));
            pairs[0].lVolume = -600;
            xt_chk("xact.source_volumes", 1, SUCCEEDED(IXACTSoundSource_SetMixBinVolumes(source, &bins)));
            xt_chk("xact.source_stop", 1, SUCCEEDED(IXACTSoundSource_StopSoundCues(source)));
            xt_chk_u32("xact.source_addref", 2, IXACTSoundSource_AddRef(source));
            xt_chk_u32("xact.source_release", 1, IXACTSoundSource_Release(source));
            xt_chk_u32("xact.source_final", 0, IXACTSoundSource_Release(source));
        }
    }

    XACTEngineDoWork();
    xt_chk("xact.engine_work_survived", 1, 1);
    xt_chk_u32("xact.engine_release_count", 1, IXACTEngine_Release(engine));
    xt_chk_u32("xact.engine_final_release", 0, IXACTEngine_Release(engine));

    engine = NULL;
    result = XACTEngineCreate(&params, &engine);
    xt_chk("xact.engine_recreate_ok", 1,
           SUCCEEDED(result) && engine != NULL);
    if(engine != NULL)
    {
        xt_chk_u32("xact.engine_recreate_release", 0,
                   IXACTEngine_Release(engine));
    }

    xt_end_and_exit();
}
