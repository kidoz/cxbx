// DirectSoundCreate is unchanged through 5849 and resolves at the independent
// 5455 symbol address. Keep the remaining build-specific methods separate.
extern SOOVPA<8> DirectSoundCreate_1_0_5849;
extern SOOVPA<13> CDirectSound_SetMixBinHeadroom_1_0_5849;
extern SOOVPA<14> IDirectSound8_SetMixBinHeadroom_1_0_5849;

SOOVPA<13> CDirectSound_DownloadEffectsImage_1_0_5455 =
{
    0, 13, XREF_DS5455_DOWNLOADEFFECTSIMAGE, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x85 }, { 0x2C, 0x8B },
        { 0x3F, 0x0C }, { 0x51, 0x68 }, { 0x68, 0xE8 },
        { 0x7D, 0x68 }, { 0x94, 0x0C }, { 0xA8, 0xE8 },
        { 0xC1, 0x5E }, { 0xD8, 0xF0 }, { 0xF2, 0x45 },
        { 0xFF, 0x75 }
    }
};

SOOVPA<9> IDirectSound8_DownloadEffectsImage_1_0_5455 =
{
    0, 9, -1, 1,
    {
        { 0x1F, XREF_DS5455_DOWNLOADEFFECTSIMAGE },
        { 0x00, 0x55 }, { 0x05, 0x18 }, { 0x0A, 0x75 },
        { 0x10, 0x10 }, { 0x15, 0x75 }, { 0x1B, 0x23 },
        { 0x1E, 0xE8 }, { 0x26, 0x00 }
    }
};

OOVPATable DSound_1_0_5455[] =
{
    {
        (OOVPA*)&DirectSoundCreate_1_0_5849,
        XTL::EmuDirectSoundCreate,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundCreate"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SetMixBinHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_SetMixBinHeadroom_1_0_5849,
        XTL::EmuIDirectSound8_SetMixBinHeadroom,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_SetMixBinHeadroom"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_DownloadEffectsImage_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_DownloadEffectsImage_1_0_5455,
        XTL::EmuIDirectSound8_DownloadEffectsImage,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_DownloadEffectsImage"
        #endif
    },
};

uint32 DSound_1_0_5455_SIZE = sizeof(DSound_1_0_5455);
