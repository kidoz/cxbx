// DSound Version 1.0.5558. The public two-argument buffer thunks
// share their bytes. Follow the calls from each unique voice or MCPX
// implementation back to the interface and redirect only that entry.
SOOVPA<12> CMcpxVoiceClient_SetEG_1_0_5558 =
{
    0, 12, XREF_DS5558_MCPX_SETEG, 0,
    {
        { 0x00, 0x55 },
        { 0x17, 0x45 },
        { 0x2E, 0xE1 },
        { 0x45, 0x18 },
        { 0x5C, 0x24 },
        { 0x73, 0x56 },
        { 0x8B, 0x28 },
        { 0xA2, 0xFF },
        { 0xB9, 0xD1 },
        { 0xD0, 0x8B },
        { 0xE7, 0x31 },
        { 0xFF, 0x88 }
    }
};

SOOVPA<13> CDirectSoundVoice_SetEG_1_0_5558 =
{
    0, 13, XREF_DS5558_VOICE_SETEG, 1,
    {
        { 0x0C, XREF_DS5558_MCPX_SETEG },
        { 0x00, 0x8B },
        { 0x01, 0x44 },
        { 0x02, 0x24 },
        { 0x03, 0x04 },
        { 0x04, 0xFF },
        { 0x05, 0x74 },
        { 0x06, 0x24 },
        { 0x08, 0x8B },
        { 0x09, 0x48 },
        { 0x0B, 0xE8 },
        { 0x10, 0xC2 },
        { 0x12, 0x00 }
    }
};

SOOVPA<13> CDirectSoundBuffer_SetEG_1_0_5558 =
{
    0, 13, XREF_DS5558_BUF_SETEG, 1,
    {
        { 0x32, XREF_DS5558_VOICE_SETEG },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x15, 0x0B },
        { 0x1C, 0x15 },
        { 0x23, 0x40 },
        { 0x2A, 0x74 },
        { 0x31, 0xE8 },
        { 0x38, 0x8B },
        { 0x41, 0xFF },
        { 0x47, 0x8B },
        { 0x4D, 0x00 }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetEG_1_0_5558 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5558_BUF_SETEG },
        { 0x00, 0x8B },
        { 0x02, 0x24 },
        { 0x04, 0xFF },
        { 0x07, 0x08 },
        { 0x09, 0xC8 },
        { 0x0C, 0xE4 },
        { 0x0E, 0xD9 },
        { 0x11, 0x23 },
        { 0x13, 0x51 },
        { 0x14, 0xE8 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

SOOVPA<12> CMcpxVoiceClient_SetFilter_1_0_5558 =
{
    0, 12, XREF_DS5558_MCPX_SETFILTER, 0,
    {
        { 0x00, 0x55 },
        { 0x17, 0x8B },
        { 0x2E, 0x8B },
        { 0x45, 0x23 },
        { 0x5C, 0xB7 },
        { 0x73, 0x75 },
        { 0x8B, 0x81 },
        { 0xA2, 0x00 },
        { 0xB9, 0x89 },
        { 0xD0, 0x0B },
        { 0xE7, 0x00 },
        { 0xFF, 0xF8 }
    }
};

SOOVPA<13> CDirectSoundVoice_SetFilter_1_0_5558 =
{
    0, 13, XREF_DS5558_VOICE_SETFILTER, 1,
    {
        { 0x0C, XREF_DS5558_MCPX_SETFILTER },
        { 0x00, 0x8B },
        { 0x01, 0x44 },
        { 0x02, 0x24 },
        { 0x03, 0x04 },
        { 0x04, 0xFF },
        { 0x05, 0x74 },
        { 0x06, 0x24 },
        { 0x08, 0x8B },
        { 0x09, 0x48 },
        { 0x0B, 0xE8 },
        { 0x10, 0xC2 },
        { 0x12, 0x00 }
    }
};

SOOVPA<13> CDirectSoundBuffer_SetFilter_1_0_5558 =
{
    0, 13, XREF_DS5558_BUF_SETFILTER, 1,
    {
        { 0x32, XREF_DS5558_VOICE_SETFILTER },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x15, 0x0B },
        { 0x1C, 0x15 },
        { 0x23, 0x40 },
        { 0x2A, 0x74 },
        { 0x31, 0xE8 },
        { 0x38, 0x8B },
        { 0x41, 0xFF },
        { 0x47, 0x8B },
        { 0x4D, 0x00 }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetFilter_1_0_5558 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5558_BUF_SETFILTER },
        { 0x00, 0x8B },
        { 0x02, 0x24 },
        { 0x04, 0xFF },
        { 0x07, 0x08 },
        { 0x09, 0xC8 },
        { 0x0C, 0xE4 },
        { 0x0E, 0xD9 },
        { 0x11, 0x23 },
        { 0x13, 0x51 },
        { 0x14, 0xE8 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

SOOVPA<12> CMcpxBuffer_Pause_1_0_5558 =
{
    0, 12, XREF_DS5558_MCPX_PAUSE, 0,
    {
        { 0x00, 0x55 },
        { 0x0A, 0x8B },
        { 0x14, 0x8A },
        { 0x1F, 0x08 },
        { 0x29, 0xBB },
        { 0x33, 0xF0 },
        { 0x3E, 0x46 },
        { 0x48, 0x83 },
        { 0x52, 0x83 },
        { 0x5D, 0x00 },
        { 0x67, 0xE8 },
        { 0x72, 0x00 }
    }
};

SOOVPA<13> CDirectSoundBuffer_Pause_1_0_5558 =
{
    0, 13, XREF_DS5558_BUF_PAUSE, 1,
    {
        { 0x35, XREF_DS5558_MCPX_PAUSE },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x15, 0x0B },
        { 0x1C, 0x15 },
        { 0x24, 0x00 },
        { 0x2B, 0x08 },
        { 0x32, 0x24 },
        { 0x3A, 0xF6 },
        { 0x3F, 0x68 },
        { 0x4A, 0x8B },
        { 0x50, 0x00 }
    }
};

SOOVPA<13> IDirectSoundBuffer_Pause_1_0_5558 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5558_BUF_PAUSE },
        { 0x00, 0x8B },
        { 0x02, 0x24 },
        { 0x04, 0xFF },
        { 0x07, 0x08 },
        { 0x09, 0xC8 },
        { 0x0C, 0xE4 },
        { 0x0E, 0xD9 },
        { 0x11, 0x23 },
        { 0x13, 0x51 },
        { 0x14, 0xE8 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

SOOVPA<12> CDirectSoundVoice_SetFrequency_1_0_5558 =
{
    0, 12, XREF_DS5558_VOICE_SETFREQUENCY, 0,
    {
        { 0x00, 0x8B },
        { 0x03, 0x08 },
        { 0x06, 0x56 },
        { 0x09, 0x24 },
        { 0x0C, 0x06 },
        { 0x0F, 0x10 },
        { 0x13, 0x50 },
        { 0x14, 0xE8 },
        { 0x19, 0x50 },
        { 0x1B, 0xE8 },
        { 0x20, 0x5E },
        { 0x23, 0x00 }
    }
};

SOOVPA<13> CDirectSoundBuffer_SetFrequency_1_0_5558 =
{
    0, 13, XREF_DS5558_BUF_SETFREQUENCY, 1,
    {
        { 0x32, XREF_DS5558_VOICE_SETFREQUENCY },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x15, 0x0B },
        { 0x1C, 0x15 },
        { 0x23, 0x40 },
        { 0x2A, 0x74 },
        { 0x31, 0xE8 },
        { 0x38, 0x8B },
        { 0x41, 0xFF },
        { 0x47, 0x8B },
        { 0x4D, 0x00 }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetFrequency_1_0_5558 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5558_BUF_SETFREQUENCY },
        { 0x00, 0x8B },
        { 0x02, 0x24 },
        { 0x04, 0xFF },
        { 0x07, 0x08 },
        { 0x09, 0xC8 },
        { 0x0C, 0xE4 },
        { 0x0E, 0xD9 },
        { 0x11, 0x23 },
        { 0x13, 0x51 },
        { 0x14, 0xE8 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

// SetHeadroom shares the complete buffer call chain with 5849.
OOVPATable DSound_1_0_5558[] =
{
    {
        (OOVPA*)&CDirectSoundVoice_SetHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetHeadroom (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetHeadroom (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer8_SetHeadroom_1_0_5849, XTL::EmuIDirectSoundBuffer8_SetHeadroom,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetHeadroom"
        #endif
    },
    {
        (OOVPA*)&CMcpxVoiceClient_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::SetEG (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetEG (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetEG_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetEG (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetEG_1_0_5558, XTL::EmuIDirectSoundBuffer8_SetEG,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetEG"
        #endif
    },
    {
        (OOVPA*)&CMcpxVoiceClient_SetFilter_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::SetFilter (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetFilter_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetFilter (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetFilter_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetFilter (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetFilter_1_0_5558, XTL::EmuIDirectSoundBuffer8_SetFilter,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetFilter"
        #endif
    },
    {
        (OOVPA*)&CMcpxBuffer_Pause_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxBuffer::Pause (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_Pause_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::Pause (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_Pause_1_0_5558, XTL::EmuIDirectSoundBuffer8_Pause,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Pause"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetFrequency_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetFrequency (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetFrequency_1_0_5558, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetFrequency (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetFrequency_1_0_5558, XTL::EmuIDirectSoundBuffer8_SetFrequency,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetFrequency"
        #endif
    },
    // The full 5933 chain matches 5558 down to CMcpxBuffer::Stop.
    { (OOVPA*)&CDirectSoundBuffer_StopExTT_1_0_5933, 0,
      #ifdef _DEBUG_TRACE
      "CMcpxBuffer::Stop (XREF)"
      #endif
    },
    { (OOVPA*)&CDirectSoundBuffer_StopExT_1_0_5933, 0,
      #ifdef _DEBUG_TRACE
      "CMcpxBuffer::StopEx (XREF)"
      #endif
    },
    { (OOVPA*)&CDirectSoundBuffer_StopEx_1_0_5933, 0,
      #ifdef _DEBUG_TRACE
      "CDirectSoundBuffer::StopEx (XREF)"
      #endif
    },
    { (OOVPA*)&IDirectSoundBuffer8_StopEx_1_0_5933, XTL::EmuIDirectSoundBuffer8_StopEx,
      #ifdef _DEBUG_TRACE
      "EmuIDirectSoundBuffer8_StopEx"
      #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_Release_1_0_4627, XTL::EmuIDirectSoundBuffer8_Release,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Release"
        #endif
    },
    // DirectSoundCreate
    {
        (OOVPA*)&DirectSoundCreate_1_0_5849,
        XTL::EmuDirectSoundCreate,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundCreate"
        #endif
    },
    // IDirectSound8::Release
    {
        (OOVPA*)&IDirectSound_Release_1_0_5849,
        XTL::EmuIDirectSound8_Release,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_Release"
        #endif
    },
    // IDirectSound8::SynchPlayback
    {
        (OOVPA*)&IDirectSound_SynchPlayback_1_0_5849,
        XTL::EmuIDirectSound8_SynchPlayback,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SynchPlayback"
        #endif
    },
    // IDirectSound8::CreateSoundBuffer
    {
        (OOVPA*)&IDirectSound8_CreateSoundBuffer_1_0_5849,
        XTL::EmuIDirectSound8_CreateSoundBuffer,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_CreateSoundBuffer"
        #endif
    },
    // IDirectSound8::SetOrientation
    {
        (OOVPA*)&IDirectSound8_SetOrientation_1_0_5849,
        XTL::EmuIDirectSound8_SetOrientation,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetOrientation"
        #endif
    },
    // IDirectSound8::DownloadEffectsImage
    {
        (OOVPA*)&IDirectSound8_DownloadEffectsImage_1_0_5849,
        XTL::EmuIDirectSound8_DownloadEffectsImage,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_DownloadEffectsImage"
        #endif
    },
    // CDirectSound::CreateSoundBuffer (XREF save)
    {
        (OOVPA*)&CDirectSound_CreateSoundBuffer_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CreateSoundBuffer (XREF)"
        #endif
    },
    // DirectSoundCreateBuffer
    {
        (OOVPA*)&DirectSoundCreateBuffer_1_0_5849,
        XTL::EmuDirectSoundCreateBuffer,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundCreateBuffer"
        #endif
    },
    // CDirectSound::CreateSoundStream (XREF save)
    {
        (OOVPA*)&CDirectSound_CreateSoundStream_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CreateSoundStream (XREF)"
        #endif
    },
    // DirectSoundCreateStream
    {
        (OOVPA*)&DirectSoundCreateStream_1_0_5849,
        XTL::EmuDirectSoundCreateStream,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundCreateStream"
        #endif
    },
    // CDirectSound::SetI3DL2Listener (XREF save)
    {
        (OOVPA*)&CDirectSound_SetI3DL2Listener_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetI3DL2Listener (XREF)"
        #endif
    },
    // IDirectSound8::SetI3DL2Listener
    {
        (OOVPA*)&IDirectSound8_SetI3DL2Listener_1_0_5849,
        XTL::EmuIDirectSound8_SetI3DL2Listener,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetI3DL2Listener"
        #endif
    },
    // CDirectSound::SetMixBinHeadroom (XREF save)
    {
        (OOVPA*)&CDirectSound_SetMixBinHeadroom_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetMixBinHeadroom (XREF)"
        #endif
    },
    // IDirectSound8::SetMixBinHeadroom
    {
        (OOVPA*)&IDirectSound8_SetMixBinHeadroom_1_0_5849,
        XTL::EmuIDirectSound8_SetMixBinHeadroom,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetMixBinHeadroom"
        #endif
    },
    // CDirectSound::SetDistanceFactor (XREF save)
    {
        (OOVPA*)&CDirectSound_SetDistanceFactor_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetDistanceFactor (XREF)"
        #endif
    },
    // IDirectSound8::SetDistanceFactor
    {
        (OOVPA*)&IDirectSound8_SetDistanceFactor_1_0_5849,
        XTL::EmuIDirectSound8_SetDistanceFactor,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetDistanceFactor"
        #endif
    },
    // CDirectSound::SetRolloffFactor (XREF save)
    {
        (OOVPA*)&CDirectSound_SetRolloffFactor_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetRolloffFactor (XREF)"
        #endif
    },
    // IDirectSound8::SetRolloffFactor
    {
        (OOVPA*)&IDirectSound8_SetRolloffFactor_1_0_5849,
        XTL::EmuIDirectSound8_SetRolloffFactor,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetRolloffFactor"
        #endif
    },
    // CDirectSound::SetDopplerFactor (XREF save)
    {
        (OOVPA*)&CDirectSound_SetDopplerFactor_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetDopplerFactor (XREF)"
        #endif
    },
    // IDirectSound8::SetDopplerFactor
    {
        (OOVPA*)&IDirectSound8_SetDopplerFactor_1_0_5849,
        XTL::EmuIDirectSound8_SetDopplerFactor,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetDopplerFactor"
        #endif
    },
    // CDirectSound::SetPosition (XREF save)
    {
        (OOVPA*)&CDirectSound_SetPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetPosition (XREF)"
        #endif
    },
    // IDirectSound8::SetPosition
    {
        (OOVPA*)&IDirectSound8_SetPosition_1_0_5849,
        XTL::EmuIDirectSound8_SetPosition,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetPosition"
        #endif
    },
    // CDirectSound::SetVelocity (XREF save)
    {
        (OOVPA*)&CDirectSound_SetVelocity_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetVelocity (XREF)"
        #endif
    },
    // IDirectSound8::SetVelocity
    {
        (OOVPA*)&IDirectSound8_SetVelocity_1_0_5849,
        XTL::EmuIDirectSound8_SetVelocity,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetVelocity"
        #endif
    },
    // CDirectSound::CommitDeferredSettings internal (XREF save)
    {
        (OOVPA*)&CDirectSound_CommitDeferredSettingsI_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CommitDeferredSettings (XREF)"
        #endif
    },
    // IDirectSound::CommitDeferredSettings
    {
        (OOVPA*)&CDirectSound_CommitDeferredSettings_1_0_5849,
        XTL::EmuCDirectSound_CommitDeferredSettings,
        #ifdef _DEBUG_TRACE
        "EmuCDirectSound_CommitDeferredSettings"
        #endif
    },
    // CDirectSoundBuffer::SetBufferData (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetBufferData_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetBufferData (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetBufferData
    {
        (OOVPA*)&IDirectSoundBuffer8_SetBufferData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetBufferData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetBufferData"
        #endif
    },
    // CDirectSoundBuffer::Play chain leaf (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_PlayT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::Play leaf (XREF)"
        #endif
    },
    // CDirectSoundBuffer::Play (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_Play_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::Play (XREF)"
        #endif
    },
    // IDirectSoundBuffer::Play
    {
        (OOVPA*)&IDirectSoundBuffer8_Play_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Play,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Play"
        #endif
    },
    // CDirectSoundBuffer::Stop (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_Stop_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::Stop (XREF)"
        #endif
    },
    // IDirectSoundBuffer::Stop
    {
        (OOVPA*)&IDirectSoundBuffer8_Stop_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Stop,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Stop"
        #endif
    },
    // CDirectSoundBuffer::SetPlayRegion (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetPlayRegion_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetPlayRegion (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetPlayRegion
    {
        (OOVPA*)&IDirectSoundBuffer8_SetPlayRegion_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetPlayRegion,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetPlayRegion"
        #endif
    },
    // CDirectSoundBuffer::SetLoopRegion (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetLoopRegion_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetLoopRegion (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetLoopRegion
    {
        (OOVPA*)&IDirectSoundBuffer8_SetLoopRegion_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetLoopRegion,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetLoopRegion"
        #endif
    },
    // CDirectSoundBuffer::SetVolume chain leaf (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetVolumeT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetVolume leaf (XREF)"
        #endif
    },
    // CDirectSoundBuffer::SetVolume (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetVolume_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetVolume (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetVolume
    {
        (OOVPA*)&IDirectSoundBuffer8_SetVolume_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetVolume,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetVolume"
        #endif
    },
    // CDirectSoundBuffer::SetCurrentPosition chain leaf (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetCurrentPositionT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetCurrentPosition leaf (XREF)"
        #endif
    },
    // CDirectSoundBuffer::SetCurrentPosition (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetCurrentPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetCurrentPosition (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetCurrentPosition
    {
        (OOVPA*)&IDirectSoundBuffer8_SetCurrentPosition_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetCurrentPosition,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetCurrentPosition"
        #endif
    },
    // CDirectSoundBuffer::GetCurrentPosition (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_GetCurrentPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::GetCurrentPosition (XREF)"
        #endif
    },
    // IDirectSoundBuffer::GetCurrentPosition
    {
        (OOVPA*)&IDirectSoundBuffer8_GetCurrentPosition_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetCurrentPosition,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_GetCurrentPosition"
        #endif
    },
    // CDirectSoundBuffer::Lock (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_Lock_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::Lock (XREF)"
        #endif
    },
    // IDirectSoundBuffer::Lock
    {
        (OOVPA*)&IDirectSoundBuffer8_Lock_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Lock,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Lock"
        #endif
    },
    // CDirectSoundVoice::SetPitch (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetPitch_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetPitch (XREF save)"
        #endif
    },
    // CDirectSoundBuffer::SetPitch
    {
        (OOVPA*)&CDirectSoundBuffer_SetPitch_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetPitch,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetPitch"
        #endif
    },
    // IDirectSoundBuffer::SetPitch
    {
        (OOVPA*)&IDirectSoundBuffer8_SetPitch_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetPitch,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetPitch"
        #endif
    },
    // CDirectSoundStream::SetPitch
    {
        (OOVPA*)&CDirectSoundStream_SetPitch_1_0_5849,
        XTL::EmuIDirectSoundStream_SetPitch,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetPitch"
        #endif
    },
    // CMcpxVoiceClient::GetVoiceProperties (XREF save)
    {
        (OOVPA*)&CMcpxVoiceClient_GetVoiceProperties_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::GetVoiceProperties (XREF save)"
        #endif
    },
    // CDirectSoundVoice::GetVoiceProperties (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_GetVoiceProperties_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::GetVoiceProperties (XREF save)"
        #endif
    },
    // CDirectSoundBuffer::GetVoiceProperties
    {
        (OOVPA*)&CDirectSoundBuffer_GetVoiceProperties_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetVoiceProperties,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_GetVoiceProperties"
        #endif
    },
    // IDirectSoundBuffer::GetVoiceProperties
    {
        (OOVPA*)&IDirectSoundBuffer8_GetVoiceProperties_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetVoiceProperties,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_GetVoiceProperties"
        #endif
    },
    // CDirectSoundStream::GetVoiceProperties
    {
        (OOVPA*)&CDirectSoundStream_GetVoiceProperties_1_0_5849,
        XTL::EmuIDirectSoundStream_GetVoiceProperties,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_GetVoiceProperties"
        #endif
    },
    // CMcpxVoiceClient::SetMixBins (XREF save)
    {
        (OOVPA*)&CMcpxVoiceClient_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::SetMixBins (XREF save)"
        #endif
    },
    // CDirectSoundVoice::SetMixBins (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetMixBins (XREF save)"
        #endif
    },
    // CDirectSoundBuffer::SetMixBins
    {
        (OOVPA*)&CDirectSoundBuffer_SetMixBins_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetMixBins,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMixBins"
        #endif
    },
    // IDirectSoundBuffer::SetMixBins
    {
        (OOVPA*)&IDirectSoundBuffer8_SetMixBins_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetMixBins,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMixBins"
        #endif
    },
    // CDirectSoundStream::SetMixBins
    {
        (OOVPA*)&CDirectSoundStream_SetMixBins_1_0_5849,
        XTL::EmuIDirectSoundStream_SetMixBins,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetMixBins"
        #endif
    },
    // CMcpxVoiceClient::SetVolume (XREF save; the SetMixBinVolumes chain leaf)
    {
        (OOVPA*)&CMcpxVoiceClient_SetVolume_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::SetVolume (XREF save; the SetMixBinVolumes chain leaf)"
        #endif
    },
    // CDirectSoundVoice::SetMixBinVolumes (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetMixBinVolumes_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetMixBinVolumes (XREF save)"
        #endif
    },
    // CDirectSoundBuffer::SetMixBinVolumes
    {
        (OOVPA*)&CDirectSoundBuffer_SetMixBinVolumes_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetMixBinVolumes,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMixBinVolumes"
        #endif
    },
    // IDirectSoundBuffer::SetMixBinVolumes
    {
        (OOVPA*)&IDirectSoundBuffer8_SetMixBinVolumes_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetMixBinVolumes,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMixBinVolumes"
        #endif
    },
    // CDirectSoundStream::SetMixBinVolumes
    {
        (OOVPA*)&CDirectSoundStream_SetMixBinVolumes_1_0_5849,
        XTL::EmuIDirectSoundStream_SetMixBinVolumes,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetMixBinVolumes"
        #endif
    },
    // CDirectSoundVoice::Set3DVoiceData (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_Set3DVoiceData_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::Set3DVoiceData (XREF save)"
        #endif
    },
    // CDirectSoundBuffer::Set3DVoiceData (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_Set3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Set3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Set3DVoiceData"
        #endif
    },
    // IDirectSoundBuffer::Set3DVoiceData
    {
        (OOVPA*)&IDirectSoundBuffer8_Set3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Set3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Set3DVoiceData"
        #endif
    },
    // CDirectSoundStream::Set3DVoiceData
    {
        (OOVPA*)&CDirectSoundStream_Set3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundStream_Set3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_Set3DVoiceData"
        #endif
    },
    // CDirectSound3DCalculator::Calculate3D
    {
        (OOVPA*)&CDirectSound3DCalculator_Calculate3D_1_0_5849,
        XTL::EmuIDirectSound3DCalculator_Calculate3D,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound3DCalculator_Calculate3D"
        #endif
    },
    // CDirectSound3DCalculator::GetVoiceData
    {
        (OOVPA*)&CDirectSound3DCalculator_GetVoiceData_1_0_5849,
        XTL::EmuIDirectSound3DCalculator_GetVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound3DCalculator_GetVoiceData"
        #endif
    },
    // CDirectSoundBuffer::GetStatus chain leaf (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_GetStatusT_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::GetStatus leaf (XREF)"
        #endif
    },
    // CDirectSoundBuffer::GetStatus (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_GetStatus_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::GetStatus (XREF)"
        #endif
    },
    // IDirectSoundBuffer::GetStatus
    {
        (OOVPA*)&IDirectSoundBuffer8_GetStatus_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_GetStatus,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_GetStatus"
        #endif
    },
    // CDirectSound::DoWork (XREF save)
    {
        (OOVPA*)&CDirectSound_DoWork_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::DoWork (XREF)"
        #endif
    },
    // DirectSoundDoWork
    {
        (OOVPA*)&DirectSoundDoWork_1_0_5849,
        XTL::EmuDirectSoundDoWork,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundDoWork"
        #endif
    },
    // CDirectSoundStream::FlushEx (XREF save)
    {
        (OOVPA*)&CDirectSoundStream_FlushExI_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundStream::FlushEx (XREF)"
        #endif
    },
    // IDirectSoundStream::FlushEx
    {
        (OOVPA*)&IDirectSoundStream_FlushEx_1_0_5849,
        XTL::EmuIDirectSoundStream_FlushEx,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_FlushEx"
        #endif
    },
    // XAudioDownloadEffectsImage
    {
        (OOVPA*)&XAudioDownloadEffectsImage_1_0_5849,
        XTL::EmuXAudioDownloadEffectsImage,
        #ifdef _DEBUG_TRACE
        "EmuXAudioDownloadEffectsImage"
        #endif
    },
    // DirectSoundUseFullHRTF
    {
        (OOVPA*)&DirectSoundUseFullHRTF_1_0_5849,
        XTL::EmuDirectSoundUseFullHRTF,
        #ifdef _DEBUG_TRACE
        "EmuDirectSoundUseFullHRTF"
        #endif
    },
};

uint32 DSound_1_0_5558_SIZE = sizeof(DSound_1_0_5558);
