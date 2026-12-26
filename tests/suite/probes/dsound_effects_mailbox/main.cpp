#include "xdk_xtrace.h"
#include <dsound.h>
#include <dsstdfx.h>

void __cdecl main()
{
    xt_begin("dsound_effects_mailbox");

    DSEFFECTIMAGELOC location;
    ZeroMemory(&location, sizeof(location));
    location.dwI3DL2ReverbIndex = GraphI3DL2_I3DL2Reverb;
    location.dwCrosstalkIndex = GraphXTalk_XTalk;

    LPDIRECTSOUND sound = NULL;
    const HRESULT createStatus = DirectSoundCreate(NULL, &sound, NULL);
    xt_chk("effects.direct_sound", 1, SUCCEEDED(createStatus) && sound != NULL);
    if(FAILED(createStatus) || sound == NULL)
    {
        xt_end_and_exit();
    }

    const char* path = "D:\\Media\\dsstdfx.bin";
    HANDLE file = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    xt_chk("effects.asset_open", 1, file != INVALID_HANDLE_VALUE);
    if(file != INVALID_HANDLE_VALUE)
    {
        xt_chk("effects.asset_size", 1, GetFileSize(file, NULL) > 0);
        CloseHandle(file);
    }

    const HRESULT status = XAudioDownloadEffectsImage(
        path, &location, XAUDIO_DOWNLOADFX_EXTERNFILE, NULL);
    xt_chk_u32("effects.status", 0, status);
    xt_chk("effects.download", 1, SUCCEEDED(status));

    xt_end_and_exit();
}
