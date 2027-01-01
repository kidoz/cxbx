#include "xdk_xtrace.h"
#include <dsound.h>
#include <dsstdfx.h>

static void CheckDescriptor(const char* prefix, LPDSEFFECTIMAGEDESC desc)
{
    char name[96];
    _snprintf(name, sizeof(name) - 1, "%s.desc_nonnull", prefix);
    name[sizeof(name) - 1] = 0;
    xt_chk(name, 1, desc != NULL);
    if(desc == NULL)
    {
        return;
    }

#define CHECK_FIELD(field, expected, actual)                 \
    _snprintf(name, sizeof(name) - 1, "%s.%s", prefix, field); \
    name[sizeof(name) - 1] = 0;                              \
    xt_chk_u32(name, expected, actual)

    CHECK_FIELD("effect_count", 9, desc->dwEffectCount);
    CHECK_FIELD("total_scratch", 0x60000, desc->dwTotalScratchSize);
    CHECK_FIELD("code0_size", 0x90, desc->aEffectMaps[0].dwCodeSize);
    CHECK_FIELD("state0_size", 0xB8, desc->aEffectMaps[0].dwStateSize);
    CHECK_FIELD("code3_size", 0x12EC, desc->aEffectMaps[3].dwCodeSize);
    CHECK_FIELD("state3_size", 0x8A8, desc->aEffectMaps[3].dwStateSize);
    CHECK_FIELD("scratch3_size", 0x5CC60, desc->aEffectMaps[3].dwScratchSize);
    CHECK_FIELD("scratch8_size", 0xA00, desc->aEffectMaps[8].dwScratchSize);
    CHECK_FIELD("code0_nonnull", 1, desc->aEffectMaps[0].lpvCodeSegment != NULL);
    CHECK_FIELD("state0_nonnull", 1, desc->aEffectMaps[0].lpvStateSegment != NULL);
    CHECK_FIELD("scratch3_nonnull", 1, desc->aEffectMaps[3].lpvScratchSegment != NULL);

    if(desc->aEffectMaps[0].lpvCodeSegment != NULL &&
       desc->aEffectMaps[0].lpvStateSegment != NULL)
    {
        const DWORD code0 = *(const DWORD*)desc->aEffectMaps[0].lpvCodeSegment;
        const DWORD state0 = *(const DWORD*)desc->aEffectMaps[0].lpvStateSegment;
        _snprintf(name, sizeof(name) - 1, "%s.code0", prefix);
        name[sizeof(name) - 1] = 0;
        xt_emitf("EV   %s=0x%08X", name, code0);
        _snprintf(name, sizeof(name) - 1, "%s.state0", prefix);
        name[sizeof(name) - 1] = 0;
        xt_emitf("EV   %s=0x%08X", name, state0);
    }
#undef CHECK_FIELD
}

void __cdecl main()
{
    xt_begin("dsound_effect_image");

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
    if(file == INVALID_HANDLE_VALUE)
    {
        xt_end_and_exit();
    }

    const DWORD size = GetFileSize(file, NULL);
    BYTE* data = (BYTE*)malloc(size);
    DWORD bytesRead = 0;
    const BOOL readOk = data != NULL && ReadFile(file, data, size, &bytesRead, NULL) && bytesRead == size;
    CloseHandle(file);
    xt_chk("effects.asset_read", 1, readOk != FALSE);
    if(!readOk)
    {
        free(data);
        xt_end_and_exit();
    }

    LPDSEFFECTIMAGEDESC xaudioDesc = NULL;
    const HRESULT xaudioStatus = XAudioDownloadEffectsImage(
        path, &location, XAUDIO_DOWNLOADFX_EXTERNFILE, &xaudioDesc);
    xt_chk_u32("effects.xaudio_status", 0, xaudioStatus);
    CheckDescriptor("effects.xaudio", xaudioDesc);

    LPDSEFFECTIMAGEDESC directDesc = NULL;
    const HRESULT directStatus = IDirectSound_DownloadEffectsImage(
        sound, data, size, &location, &directDesc);
    xt_chk_u32("effects.direct_status", 0, directStatus);
    CheckDescriptor("effects.direct", directDesc);

    const HRESULT nullDescStatus = XAudioDownloadEffectsImage(
        path, &location, XAUDIO_DOWNLOADFX_EXTERNFILE, NULL);
    xt_chk_u32("effects.null_desc_status", 0, nullDescStatus);

    free(data);
    IDirectSound_Release(sound);
    xt_end_and_exit();
}
