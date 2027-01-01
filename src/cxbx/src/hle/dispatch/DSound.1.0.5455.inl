// DirectSoundCreate is unchanged through 5849 and resolves at the independent
// 5455 symbol address. Keep the remaining build-specific methods separate.
extern SOOVPA<8> DirectSoundCreate_1_0_5849;
extern SOOVPA<8> CDirectSound_CreateSoundBuffer_1_0_5849;
extern SOOVPA<9> IDirectSound8_CreateSoundBuffer_1_0_5849;
extern SOOVPA<8> CDirectSound_CreateSoundStream_1_0_5849;
extern SOOVPA<14> IDirectSound8_CreateSoundStream_1_0_5849;
extern SOOVPA<8> IDirectSound_Release_1_0_5849;
extern SOOVPA<8> IDirectSoundBuffer_Release_1_0_4627;
extern SOOVPA<8> CDirectSoundStream_FlushExI_1_0_5849;
extern SOOVPA<9> IDirectSoundStream_FlushEx_1_0_5849;
extern SOOVPA<8> CDirectSound_SetI3DL2Listener_1_0_5849;
extern SOOVPA<9> IDirectSound8_SetI3DL2Listener_1_0_5849;
extern SOOVPA<12> CDirectSound_SetAllParameters_1_0_5849;
extern SOOVPA<9> IDirectSound8_SetAllParameters_1_0_3936;
extern SOOVPA<12> CDirectSoundVoice_SetHeadroom_1_0_5849;
extern SOOVPA<13> CDirectSoundBuffer_SetHeadroom_1_0_5849;
extern SOOVPA<13> IDirectSoundBuffer8_SetHeadroom_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_Lock_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_Lock_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_SetBufferData_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_SetBufferData_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_SetVolumeT_1_0_5849;
extern SOOVPA<9> CDirectSoundBuffer_SetVolume_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_SetVolume_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_SetCurrentPositionT_1_0_5849;
extern SOOVPA<9> CDirectSoundBuffer_SetCurrentPosition_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_SetCurrentPosition_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_PlayT_1_0_5849;
extern SOOVPA<9> CDirectSoundBuffer_Play_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_Play_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_SetLoopRegion_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_SetLoopRegion_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_Stop_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_Stop_1_0_5849;
extern SOOVPA<13> CDirectSound_SynchPlayback_1_0_5849;
extern SOOVPA<13> IDirectSound_SynchPlaybackXRef_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_GetStatusT_1_0_5849;
extern SOOVPA<9> CDirectSoundBuffer_GetStatus_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_GetStatus_1_0_5849;
extern SOOVPA<8> CDirectSoundBuffer_GetCurrentPosition_1_0_5849;
extern SOOVPA<9> IDirectSoundBuffer8_GetCurrentPosition_1_0_5849;
extern SOOVPA<12> CDirectSoundVoice_SetFrequency_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_SetFrequency_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_SetFrequency_1_0_5558;
extern SOOVPA<12> CMcpxVoiceClient_SetEG_1_0_5558;
extern SOOVPA<13> CDirectSoundVoice_SetEG_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_SetEG_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_SetEG_1_0_5558;
extern SOOVPA<12> CMcpxVoiceClient_SetMixBins_1_0_5849;
extern SOOVPA<13> CDirectSoundVoice_SetMixBins_1_0_5849;
extern SOOVPA<13> CDirectSoundBuffer_SetMixBins_1_0_5849;
extern SOOVPA<13> IDirectSoundBuffer8_SetMixBins_1_0_5849;
extern SOOVPA<16> CDirectSoundVoice_SetPitch_1_0_5849;
extern SOOVPA<13> CDirectSoundBuffer_SetPitch_1_0_5849;
extern SOOVPA<13> IDirectSoundBuffer8_SetPitch_1_0_5849;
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

SOOVPA<13> CDirectSound_GetEffectData_1_0_5455 =
{
    0, 13, XREF_DS5455_GETEFFECTDATA, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x85 }, { 0x2C, 0x45 },
        { 0x3F, 0x75 }, { 0x5A, 0x5E }, { 0x6E, 0xF0 },
        { 0x88, 0x44 }, { 0x94, 0x5C }, { 0xAA, 0x0B },
        { 0xBF, 0xE8 }, { 0xD4, 0x8B }, { 0xEE, 0x00 },
        { 0xFF, 0xFC }
    }
};

SOOVPA<13> CDirectSound_GetEffectDataAlt_1_0_5455 =
{
    0, 13, XREF_DS5455_GETEFFECTDATA, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x85 }, { 0x2C, 0x45 },
        { 0x3F, 0x75 }, { 0x5A, 0x5E }, { 0x6E, 0xF0 },
        { 0x88, 0x44 }, { 0x94, 0x00 }, { 0xAC, 0xC2 },
        { 0xBF, 0xF3 }, { 0xCD, 0xA3 }, { 0xF3, 0x0C },
        { 0xFF, 0x14 }
    }
};

SOOVPA<9> IDirectSound8_GetEffectData_1_0_5455 =
{
    0, 9, -1, 1,
    {
        { 0x1F, XREF_DS5455_GETEFFECTDATA },
        { 0x00, 0x55 }, { 0x05, 0x18 }, { 0x0A, 0x75 },
        { 0x10, 0x10 }, { 0x15, 0x75 }, { 0x1B, 0x23 },
        { 0x1E, 0xE8 }, { 0x26, 0x00 }
    }
};

SOOVPA<13> CDirectSound_SetEffectData_1_0_5455 =
{
    0, 13, XREF_DS5455_SETEFFECTDATA, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x85 }, { 0x2C, 0x45 },
        { 0x3F, 0x75 }, { 0x4F, 0x68 }, { 0x66, 0xE8 },
        { 0x7B, 0x68 }, { 0x94, 0x48 }, { 0xAB, 0xF8 },
        { 0xBF, 0x14 }, { 0xD4, 0xF6 }, { 0xEA, 0x44 },
        { 0xFF, 0x8B }
    }
};

SOOVPA<13> CDirectSound_SetEffectDataAlt_1_0_5455 =
{
    0, 13, XREF_DS5455_SETEFFECTDATA, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x85 }, { 0x2C, 0x45 },
        { 0x3F, 0x75 }, { 0x4F, 0x68 }, { 0x66, 0xE8 },
        { 0x7B, 0x68 }, { 0x94, 0x48 }, { 0xAB, 0xF8 },
        { 0xBF, 0x14 }, { 0xD4, 0xF6 }, { 0xEA, 0x44 },
        { 0xFF, 0x0B }
    }
};

SOOVPA<17> IDirectSound8_SetEffectData_1_0_5455 =
{
    0, 17, -1, 1,
    {
        { 0x22, XREF_DS5455_SETEFFECTDATA },
        { 0x00, 0x55 }, { 0x03, 0xFF }, { 0x06, 0x8B },
        { 0x09, 0xFF }, { 0x0C, 0x8B }, { 0x0E, 0xFF },
        { 0x11, 0x83 }, { 0x14, 0xFF }, { 0x17, 0xF7 },
        { 0x19, 0xFF }, { 0x1C, 0x1B }, { 0x1E, 0x23 },
        { 0x20, 0x51 }, { 0x21, 0xE8 }, { 0x26, 0x5D },
        { 0x27, 0xC2 }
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

SOOVPA<13> IDirectSoundStream_Process_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x16 }, { 0x2D, 0x8B },
        { 0x40, 0xFF }, { 0x55, 0x8B }, { 0x63, 0x68 },
        { 0x78, 0xE8 }, { 0x8D, 0x68 }, { 0xAA, 0x10 },
        { 0xC4, 0x5E }, { 0xDA, 0xF0 }, { 0xE1, 0x68 },
        { 0xFF, 0x12 }
    }
};

SOOVPA<13> IDirectSoundStream_GetStatus_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x56 }, { 0x15, 0x0B }, { 0x2A, 0x24 },
        { 0x3F, 0x68 }, { 0x55, 0x53 }, { 0x6A, 0x0B },
        { 0x7F, 0x75 }, { 0x94, 0xF6 }, { 0xA9, 0xE8 },
        { 0xC2, 0x5E }, { 0xD7, 0xF0 }, { 0xF1, 0x44 },
        { 0xFF, 0x00 }
    }
};

SOOVPA<13> CMcpxAPU_SetMixBinHeadroom_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x55 }, { 0x0F, 0xE8 }, { 0x2A, 0x01 },
        { 0x41, 0xC9 }, { 0x55, 0xF8 }, { 0x6D, 0x2B },
        { 0x7F, 0xDC }, { 0x94, 0xE8 }, { 0xAA, 0x00 },
        { 0xC1, 0x11 }, { 0xD4, 0x04 }, { 0xE9, 0xC3 },
        { 0xF9, 0x68 }
    }
};

SOOVPA<13> CMcpxAPU_SetMixBinHeadroomAlt_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x55 }, { 0x0F, 0xE8 }, { 0x2A, 0x01 },
        { 0x41, 0xC9 }, { 0x55, 0x31 }, { 0x6A, 0x04 },
        { 0x7F, 0xEC }, { 0x94, 0x66 }, { 0xAA, 0x7E },
        { 0xBF, 0xE8 }, { 0xD4, 0x00 }, { 0xE9, 0x6A },
        { 0xFA, 0xE8 }
    }
};

SOOVPA<13> CDirectSound_EnableHeadphones_1_0_5455 =
{
    0, 13, XREF_DS5455_ENABLEHEADPHONES, 0,
    {
        { 0x00, 0x55 }, { 0x19, 0x89 }, { 0x22, 0x68 },
        { 0x3F, 0xE8 }, { 0x53, 0xBF }, { 0x6B, 0x75 },
        { 0x7B, 0x8C }, { 0x94, 0x07 }, { 0xAA, 0xC6 },
        { 0xBF, 0x00 }, { 0xD4, 0xB4 }, { 0xE9, 0x00 },
        { 0xFF, 0xB7 }
    }
};

SOOVPA<12> IDirectSound8_EnableHeadphones_1_0_5455 =
{
    0, 12, -1, 1,
    {
        { 0x15, XREF_DS5455_ENABLEHEADPHONES },
        { 0x00, 0x8B }, { 0x04, 0xFF }, { 0x08, 0x8B },
        { 0x0A, 0x83 }, { 0x0D, 0xF7 }, { 0x0F, 0x1B },
        { 0x11, 0x23 }, { 0x13, 0x51 }, { 0x14, 0xE8 },
        { 0x19, 0xC2 }, { 0x1A, 0x08 }
    }
};

SOOVPA<13> CMcpxAPU_SynchPlayback_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x55 }, { 0x15, 0x34 }, { 0x2A, 0x05 },
        { 0x3F, 0x6A }, { 0x57, 0xC9 }, { 0x6A, 0x03 },
        { 0x7F, 0x00 }, { 0x94, 0x83 }, { 0xAA, 0x84 },
        { 0xC1, 0xDF }, { 0xD5, 0x0F }, { 0xEA, 0x00 },
        { 0xFF, 0x00 }
    }
};

SOOVPA<13> CMcpxBuffer_Stop_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x53 }, { 0x15, 0x10 }, { 0x2A, 0x03 },
        { 0x3C, 0xE8 }, { 0x55, 0x48 }, { 0x64, 0xE8 },
        { 0x7F, 0x57 }, { 0x94, 0xEC }, { 0xA9, 0x85 },
        { 0xC0, 0x8D }, { 0xD4, 0x66 }, { 0xE9, 0x00 },
        { 0xFF, 0x7C }
    }
};

SOOVPA<13> CMcpxBuffer_StopAlt_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x53 }, { 0x0B, 0xFF }, { 0x16, 0x01 },
        { 0x22, 0x46 }, { 0x2D, 0x0C }, { 0x38, 0x7C },
        { 0x44, 0x86 }, { 0x4B, 0x08 }, { 0x5A, 0x8B },
        { 0x64, 0xE8 }, { 0x73, 0x00 }, { 0x7C, 0x8B },
        { 0x88, 0x5F }
    }
};

SOOVPA<13> CMcpxVoiceClient_SetLFO_1_0_5455 =
{
    0, 13, XREF_DS5455_MCPX_SETLFO, 0,
    {
        { 0x00, 0x55 }, { 0x17, 0x8B }, { 0x2A, 0xE1 },
        { 0x3F, 0x4E }, { 0x55, 0x14 }, { 0x6A, 0x75 },
        { 0x80, 0x33 }, { 0x94, 0x2C }, { 0xAA, 0x40 },
        { 0xBF, 0x15 }, { 0xD4, 0x0F }, { 0xE9, 0x18 },
        { 0xFF, 0x03 }
    }
};

SOOVPA<13> CDirectSoundVoice_SetLFO_1_0_5455 =
{
    0, 13, XREF_DS5455_VOICE_SETLFO, 1,
    {
        { 0x0C, XREF_DS5455_MCPX_SETLFO },
        { 0x00, 0x8B }, { 0x01, 0x44 }, { 0x02, 0x24 },
        { 0x03, 0x04 }, { 0x04, 0xFF }, { 0x05, 0x74 },
        { 0x06, 0x24 }, { 0x08, 0x8B }, { 0x09, 0x48 },
        { 0x0B, 0xE8 }, { 0x10, 0xC2 }, { 0x12, 0x00 }
    }
};

SOOVPA<13> CDirectSoundBuffer_SetLFO_1_0_5455 =
{
    0, 13, XREF_DS5455_BUF_SETLFO, 1,
    {
        { 0x32, XREF_DS5455_VOICE_SETLFO },
        { 0x00, 0x56 }, { 0x07, 0x3D }, { 0x0E, 0xB6 },
        { 0x15, 0x0B }, { 0x1C, 0x15 }, { 0x23, 0x40 },
        { 0x2A, 0x74 }, { 0x31, 0xE8 }, { 0x38, 0x8B },
        { 0x41, 0xFF }, { 0x47, 0x8B }, { 0x4D, 0x00 }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetLFO_1_0_5455 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5455_BUF_SETLFO },
        { 0x00, 0x8B }, { 0x02, 0x24 }, { 0x04, 0xFF },
        { 0x07, 0x08 }, { 0x09, 0xC8 }, { 0x0C, 0xE4 },
        { 0x0E, 0xD9 }, { 0x11, 0x23 }, { 0x13, 0x51 },
        { 0x14, 0xE8 }, { 0x19, 0xC2 }, { 0x1B, 0x00 }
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
        (OOVPA*)&CDirectSound_CreateSoundBuffer_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_CreateSoundBuffer_1_0_5849,
        XTL::EmuIDirectSound8_CreateSoundBuffer,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_CreateSoundBuffer"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_CreateSoundStream_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_CreateSoundStream_1_0_5849,
        XTL::EmuIDirectSound8_CreateSoundStream,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_CreateSoundStream"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundStream_Process_1_0_5455,
        XTL::EmuCDirectSoundStream_Process,
        #ifdef _DEBUG_TRACE
        "XTL::EmuCDirectSoundStream_Process"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundStream_GetStatus_1_0_5455,
        XTL::EmuCDirectSoundStream_GetStatus,
        #ifdef _DEBUG_TRACE
        "XTL::EmuCDirectSoundStream_GetStatus"
        #endif
    },
    {
        (OOVPA*)&IDirectSound_Release_1_0_5849,
        XTL::EmuIDirectSound8_Release,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_Release"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_Release_1_0_4627,
        XTL::EmuIDirectSoundBuffer8_Release,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_Release"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundStream_FlushExI_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundStream_FlushEx_1_0_5849,
        XTL::EmuIDirectSoundStream_FlushEx,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundStream_FlushEx"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SetI3DL2Listener_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_SetI3DL2Listener_1_0_5849,
        XTL::EmuIDirectSound8_SetI3DL2Listener,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_SetI3DL2Listener"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SetAllParameters_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_SetAllParameters_1_0_3936,
        XTL::EmuIDirectSound8_SetAllParameters,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_SetAllParameters"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetHeadroom_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetHeadroom,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetHeadroom"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_Lock_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_Lock_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Lock,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_Lock"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetBufferData_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetBufferData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetBufferData,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetBufferData"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetVolumeT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetVolume_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetVolume,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetVolume"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetVolume_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetVolume,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetVolume"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetCurrentPositionT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetCurrentPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetCurrentPosition_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetCurrentPosition,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetCurrentPosition"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_PlayT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_Play_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_Play_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Play,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_Play"
        #endif
    },
    {
        (OOVPA*)&CMcpxBuffer_Stop_1_0_5455,
        XTL::EmuMcpxBuffer_Stop,
        #ifdef _DEBUG_TRACE
        "EmuMcpxBuffer_Stop"
        #endif
    },
    {
        (OOVPA*)&CMcpxBuffer_StopAlt_1_0_5455,
        XTL::EmuMcpxBuffer_Stop,
        #ifdef _DEBUG_TRACE
        "EmuMcpxBuffer_Stop"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetLoopRegion_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetLoopRegion_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetLoopRegion,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetLoopRegion"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_Stop_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Stop,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_Stop"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_Stop_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Stop,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_Stop"
        #endif
    },
    {
        (OOVPA*)&CMcpxAPU_SetMixBinHeadroom_1_0_5455,
        XTL::EmuMcpxApu_SetMixBinHeadroom,
        #ifdef _DEBUG_TRACE
        "EmuMcpxApu_SetMixBinHeadroom"
        #endif
    },
    {
        (OOVPA*)&CMcpxAPU_SetMixBinHeadroomAlt_1_0_5455,
        XTL::EmuMcpxApu_SetMixBinHeadroom,
        #ifdef _DEBUG_TRACE
        "EmuMcpxApu_SetMixBinHeadroom"
        #endif
    },
    {
        (OOVPA*)&CMcpxAPU_SynchPlayback_1_0_5455,
        XTL::EmuMcpxApu_SynchPlayback,
        #ifdef _DEBUG_TRACE
        "XTL::EmuMcpxApu_SynchPlayback"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SynchPlayback_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound_SynchPlaybackXRef_1_0_5849,
        XTL::EmuIDirectSound8_SynchPlayback,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_SynchPlayback"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_EnableHeadphones_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_EnableHeadphones_1_0_5455,
        XTL::EmuIDirectSound8_EnableHeadphones,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_EnableHeadphones"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_GetStatusT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_GetStatus_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_GetStatus_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetStatus,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_GetStatus"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_GetCurrentPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_GetCurrentPosition_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetCurrentPosition,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_GetCurrentPosition"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetFrequency_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetFrequency_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetFrequency_1_0_5558,
        XTL::EmuIDirectSoundBuffer8_SetFrequency,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetFrequency"
        #endif
    },
    {
        (OOVPA*)&CMcpxVoiceClient_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetEG_1_0_5558,
        XTL::EmuIDirectSoundBuffer8_SetEG,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetEG"
        #endif
    },
    {
        (OOVPA*)&CMcpxVoiceClient_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetMixBins_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetMixBins,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetMixBins"
        #endif
    },
    {
        (OOVPA*)&CMcpxVoiceClient_SetLFO_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetLFO_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetLFO_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetLFO_1_0_5455,
        XTL::EmuIDirectSoundBuffer8_SetLFO,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetLFO"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetPitch_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetPitch_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetPitch,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetPitch"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetPitch_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetPitch,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSoundBuffer8_SetPitch"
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
    {
        (OOVPA*)&CDirectSound_SetEffectData_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SetEffectDataAlt_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_SetEffectData_1_0_5455,
        XTL::EmuIDirectSound8_SetEffectData,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_SetEffectData"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_GetEffectData_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_GetEffectDataAlt_1_0_5455, 0,
        #ifdef _DEBUG_TRACE
        "0"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_GetEffectData_1_0_5455,
        XTL::EmuIDirectSound8_GetEffectData,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirectSound8_GetEffectData"
        #endif
    },
};

uint32 DSound_1_0_5455_SIZE = sizeof(DSound_1_0_5455);
