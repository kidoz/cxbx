// DirectSound 5344 uses the later public wrapper ABI and build-specific listener state.
// Distinguish the 5344 listener setters by both their destination field
// and the flag marking it dirty. These offsets changed in later builds.
SOOVPA<9> CDirectSound_SetDistanceFactor_1_0_5344 =
{
    0, 9, XREF_DS5849_SETDISTANCEFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x6C },
        { 0x3C, 0x08 },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

SOOVPA<9> CDirectSound_SetDopplerFactor_1_0_5344 =
{
    0, 9, XREF_DS5849_SETDOPPLERFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x74 },
        { 0x3C, 0x20 },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

SOOVPA<9> CDirectSound_SetRolloffFactor_1_0_5344 =
{
    0, 9, XREF_DS5849_SETROLLOFFFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x70 },
        { 0x3C, 0x10 },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

SOOVPA<11> CDirectSound_SetPosition_1_0_5344 =
{
    0, 11, XREF_DS5849_SETPOSITION, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0x0F },
        { 0x1F, 0x15 },
        { 0x30, 0x08 },
        { 0x39, 0x3C },
        { 0x41, 0x40 },
        { 0x49, 0x44 },
        { 0x4F, 0x01 },
        { 0x51, 0x45 },
        { 0x61, 0x68 },
        { 0x72, 0x00 }
    }
};

SOOVPA<11> CDirectSound_SetVelocity_1_0_5344 =
{
    0, 11, XREF_DS5849_SETVELOCITY, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0x0F },
        { 0x1F, 0x15 },
        { 0x30, 0x08 },
        { 0x39, 0x48 },
        { 0x41, 0x4C },
        { 0x49, 0x50 },
        { 0x4F, 0x02 },
        { 0x51, 0x45 },
        { 0x61, 0x68 },
        { 0x72, 0x00 }
    }
};

// ?CommitDeferredSettings@CDirectSound@DirectSound@@QAGJXZ (dsound.lib, 155 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<12> CDirectSound_CommitDeferredSettingsI_1_0_5344 =
{
    0, 12, XREF_DS5849_COMMITDEFERRED, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0x00 },
        { 0x1C, 0x0B },
        { 0x2A, 0x40 },
        { 0x3A, 0x8B },
        { 0x46, 0xE8 },
        { 0x54, 0x5E },
        { 0x63, 0x8B },
        { 0x70, 0x34 },
        { 0x7D, 0xE8 },
        { 0x8A, 0x68 },
        { 0x9A, 0x00 }
    }
};

// _IDirectSound_CommitDeferredSettings@4 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_COMMITDEFERRED)
SOOVPA<13> CDirectSound_CommitDeferredSettings_1_0_5344 =
{
    0, 13, -1, 1,
    {
        { 0x11, XREF_DS5849_COMMITDEFERRED },
        { 0x00, 0x8B },
        { 0x01, 0x44 },
        { 0x02, 0x24 },
        { 0x04, 0x8B },
        { 0x06, 0x83 },
        { 0x08, 0xF8 },
        { 0x0A, 0xD9 },
        { 0x0C, 0xC9 },
        { 0x0E, 0xC8 },
        { 0x10, 0xE8 },
        { 0x15, 0xC2 },
        { 0x17, 0x00 }
    }
};

OOVPATable DSound_1_0_5344[] =
{
    {
        (OOVPA*)&IDirectSoundBuffer_Release_1_0_4627,
        XTL::EmuIDirectSoundBuffer8_Release,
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
        (OOVPA*)&CDirectSound_SetDistanceFactor_1_0_5344, 0,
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
        (OOVPA*)&CDirectSound_SetRolloffFactor_1_0_5344, 0,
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
        (OOVPA*)&CDirectSound_SetDopplerFactor_1_0_5344, 0,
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
        (OOVPA*)&CDirectSound_SetPosition_1_0_5344, 0,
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
        (OOVPA*)&CDirectSound_SetVelocity_1_0_5344, 0,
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
        (OOVPA*)&CDirectSound_CommitDeferredSettingsI_1_0_5344, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CommitDeferredSettings (XREF)"
        #endif
    },
    // IDirectSound::CommitDeferredSettings
    {
        (OOVPA*)&CDirectSound_CommitDeferredSettings_1_0_5344,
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

uint32 DSound_1_0_5344_SIZE = sizeof(DSound_1_0_5344);
