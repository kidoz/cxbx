// XDK 5233 DirectSound entry points verified against the target title.

#ifdef _DEBUG_TRACE
#define DSOUND_5233_TRACE_NAME(Name) , #Name
#else
#define DSOUND_5233_TRACE_NAME(Name)
#endif

// Stream setters have the same wrapper shape. Select the envelope generator
// through the voice method that calls the MCPX envelope implementation.
SOOVPA<13> CDirectSoundStream_SetEG_1_0_5233 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5558_VOICE_SETEG },
        { 0x00, 0x56 },
        { 0x01, 0xE8 },
        { 0x0F, 0xF0 },
        { 0x10, 0x74 },
        { 0x12, 0x85 },
        { 0x16, 0x68 },
        { 0x29, 0x44 },
        { 0x2E, 0x74 },
        { 0x33, 0x04 },
        { 0x35, 0xE8 },
        { 0x4F, 0xC2 },
        { 0x50, 0x08 }
    }
};

// Buffer setters share their public wrappers. Match the voice field store,
// then the buffer call and finally the interface adjustment and stack size.
SOOVPA<14> CDirectSoundVoice_SetMaxDistance_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETMAXDISTANCE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x38 }, { 0x1D, 0x83 },
        { 0x1F, 0x78 }, { 0x20, 0x04 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

SOOVPA<12> CDirectSoundBuffer_SetMaxDistance_1_0_5233 =
{
    0, 12, XREF_DS5233_BUF_SETMAXDISTANCE, 1,
    {
        { 0x3A, XREF_DS5233_VOICE_SETMAXDISTANCE }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0xD9 }, { 0x2B, 0x0C }, { 0x30, 0x14 }, { 0x32, 0xD9 },
        { 0x38, 0x14 }, { 0x39, 0xE8 }, { 0x53, 0xC2 }, { 0x54, 0x0C }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetMaxDistance_1_0_5233 =
{
    0, 13, -1, 1,
    {
        { 0x1D, XREF_DS5233_BUF_SETMAXDISTANCE }, { 0x00, 0xFF }, { 0x03, 0x0C }, { 0x04, 0xD9 },
        { 0x07, 0x0C }, { 0x0C, 0x51 }, { 0x0F, 0xD9 }, { 0x12, 0x83 },
        { 0x14, 0xE4 }, { 0x1B, 0x51 }, { 0x1C, 0xE8 }, { 0x21, 0xC2 },
        { 0x22, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetMinDistance_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETMINDISTANCE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x34 }, { 0x1D, 0x83 },
        { 0x1F, 0x78 }, { 0x20, 0x04 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

SOOVPA<12> CDirectSoundBuffer_SetMinDistance_1_0_5233 =
{
    0, 12, XREF_DS5233_BUF_SETMINDISTANCE, 1,
    {
        { 0x3A, XREF_DS5233_VOICE_SETMINDISTANCE }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0xD9 }, { 0x2B, 0x0C }, { 0x30, 0x14 }, { 0x32, 0xD9 },
        { 0x38, 0x14 }, { 0x39, 0xE8 }, { 0x53, 0xC2 }, { 0x54, 0x0C }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetMinDistance_1_0_5233 =
{
    0, 13, -1, 1,
    {
        { 0x1D, XREF_DS5233_BUF_SETMINDISTANCE }, { 0x00, 0xFF }, { 0x03, 0x0C }, { 0x04, 0xD9 },
        { 0x07, 0x0C }, { 0x0C, 0x51 }, { 0x0F, 0xD9 }, { 0x12, 0x83 },
        { 0x14, 0xE4 }, { 0x1B, 0x51 }, { 0x1C, 0xE8 }, { 0x21, 0xC2 },
        { 0x22, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetMode_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETMODE, 0,
    {
        { 0x00, 0xF6 }, { 0x02, 0x24 }, { 0x03, 0x0C }, { 0x05, 0x8B },
        { 0x0B, 0x10 }, { 0x0E, 0xB4 }, { 0x12, 0x8B }, { 0x16, 0x89 },
        { 0x17, 0x51 }, { 0x18, 0x3C }, { 0x19, 0x75 }, { 0x1C, 0xE8 },
        { 0x23, 0xC2 }, { 0x24, 0x0C }
    }
};

SOOVPA<11> CDirectSoundBuffer_SetMode_1_0_5233 =
{
    0, 11, XREF_DS5233_BUF_SETMODE, 1,
    {
        { 0x36, XREF_DS5233_VOICE_SETMODE }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0x57 }, { 0x2C, 0x14 }, { 0x30, 0x14 }, { 0x34, 0x14 },
        { 0x35, 0xE8 }, { 0x4F, 0xC2 }, { 0x50, 0x0C }
    }
};

SOOVPA<11> IDirectSoundBuffer_SetMode_1_0_5233 =
{
    0, 11, -1, 1,
    {
        { 0x19, XREF_DS5233_BUF_SETMODE }, { 0x00, 0x8B }, { 0x07, 0x0C }, { 0x0D, 0x0C },
        { 0x0E, 0x83 }, { 0x10, 0xE4 }, { 0x12, 0xD9 }, { 0x17, 0x51 },
        { 0x18, 0xE8 }, { 0x1D, 0xC2 }, { 0x1E, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetPosition_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETPOSITION, 0,
    {
        { 0x00, 0x55 }, { 0x08, 0x10 }, { 0x0B, 0xB4 }, { 0x12, 0x89 },
        { 0x14, 0x04 }, { 0x23, 0x08 }, { 0x32, 0x0C }, { 0x3C, 0x66 },
        { 0x3F, 0x78 }, { 0x40, 0xFF }, { 0x41, 0x01 }, { 0x49, 0xE8 },
        { 0x51, 0xC2 }, { 0x52, 0x14 }
    }
};

SOOVPA<11> CDirectSoundBuffer_SetPosition_1_0_5233 =
{
    0, 11, XREF_DS5233_BUF_SETPOSITION, 1,
    {
        { 0x4A, XREF_DS5233_VOICE_SETPOSITION }, { 0x00, 0x55 }, { 0x04, 0xE8 }, { 0x2B, 0xD9 },
        { 0x30, 0x75 }, { 0x34, 0x0C }, { 0x3C, 0xD9 }, { 0x46, 0xFF },
        { 0x49, 0xE8 }, { 0x64, 0xC2 }, { 0x65, 0x14 }
    }
};

SOOVPA<12> IDirectSoundBuffer_SetPosition_1_0_5233 =
{
    0, 12, -1, 1,
    {
        { 0x2D, XREF_DS5233_BUF_SETPOSITION }, { 0x00, 0x55 }, { 0x05, 0x18 }, { 0x09, 0x8B },
        { 0x0F, 0xD9 }, { 0x18, 0x83 }, { 0x1A, 0xE4 }, { 0x22, 0x45 },
        { 0x2B, 0x51 }, { 0x2C, 0xE8 }, { 0x32, 0xC2 }, { 0x33, 0x14 }
    }
};

SOOVPA<14> CDirectSoundVoice_SetRolloffFactor_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETROLLOFFFACTOR, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x44 }, { 0x1D, 0x83 },
        { 0x1F, 0x78 }, { 0x20, 0x04 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

SOOVPA<12> CDirectSoundBuffer_SetRolloffFactor_1_0_5233 =
{
    0, 12, XREF_DS5233_BUF_SETROLLOFFFACTOR, 1,
    {
        { 0x3A, XREF_DS5233_VOICE_SETROLLOFFFACTOR }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0xD9 }, { 0x2B, 0x0C }, { 0x30, 0x14 }, { 0x32, 0xD9 },
        { 0x38, 0x14 }, { 0x39, 0xE8 }, { 0x53, 0xC2 }, { 0x54, 0x0C }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetRolloffFactor_1_0_5233 =
{
    0, 13, -1, 1,
    {
        { 0x1D, XREF_DS5233_BUF_SETROLLOFFFACTOR }, { 0x00, 0xFF }, { 0x03, 0x0C }, { 0x04, 0xD9 },
        { 0x07, 0x0C }, { 0x0C, 0x51 }, { 0x0F, 0xD9 }, { 0x12, 0x83 },
        { 0x14, 0xE4 }, { 0x1B, 0x51 }, { 0x1C, 0xE8 }, { 0x21, 0xC2 },
        { 0x22, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetConeAngles_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETCONEANGLES, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x11, 0x89 },
        { 0x13, 0x1C }, { 0x21, 0x89 }, { 0x23, 0x20 }, { 0x2E, 0x49 },
        { 0x30, 0x10 }, { 0x31, 0xF6 }, { 0x32, 0x44 }, { 0x38, 0x50 },
        { 0x40, 0xC2 }, { 0x41, 0x10 }
    }
};

SOOVPA<12> CDirectSoundBuffer_SetConeAngles_1_0_5233 =
{
    0, 12, XREF_DS5233_BUF_SETCONEANGLES, 1,
    {
        { 0x3A, XREF_DS5233_VOICE_SETCONEANGLES }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0x57 }, { 0x2C, 0x18 }, { 0x30, 0x18 }, { 0x34, 0x18 },
        { 0x38, 0x18 }, { 0x39, 0xE8 }, { 0x53, 0xC2 }, { 0x54, 0x10 }
    }
};

SOOVPA<11> IDirectSoundBuffer_SetConeAngles_1_0_5233 =
{
    0, 11, -1, 1,
    {
        { 0x1D, XREF_DS5233_BUF_SETCONEANGLES }, { 0x00, 0xFF }, { 0x03, 0x10 }, { 0x0B, 0x10 },
        { 0x11, 0x10 }, { 0x12, 0x83 }, { 0x14, 0xE4 }, { 0x1B, 0x51 },
        { 0x1C, 0xE8 }, { 0x21, 0xC2 }, { 0x22, 0x10 }
    }
};

SOOVPA<14> CDirectSoundVoice_SetVelocity_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETVELOCITY, 0,
    {
        { 0x00, 0x55 }, { 0x08, 0x10 }, { 0x0B, 0xB4 }, { 0x12, 0x89 },
        { 0x14, 0x10 }, { 0x23, 0x14 }, { 0x32, 0x18 }, { 0x3C, 0x80 },
        { 0x3F, 0x80 }, { 0x40, 0xF6 }, { 0x41, 0x45 }, { 0x49, 0xF1 },
        { 0x4F, 0xC2 }, { 0x50, 0x14 }
    }
};

SOOVPA<11> CDirectSoundBuffer_SetVelocity_1_0_5233 =
{
    0, 11, XREF_DS5233_BUF_SETVELOCITY, 1,
    {
        { 0x4A, XREF_DS5233_VOICE_SETVELOCITY }, { 0x00, 0x55 }, { 0x04, 0xE8 }, { 0x2B, 0xD9 },
        { 0x30, 0x75 }, { 0x34, 0x0C }, { 0x3C, 0xD9 }, { 0x46, 0xFF },
        { 0x49, 0xE8 }, { 0x64, 0xC2 }, { 0x65, 0x14 }
    }
};

SOOVPA<12> IDirectSoundBuffer_SetVelocity_1_0_5233 =
{
    0, 12, -1, 1,
    {
        { 0x2D, XREF_DS5233_BUF_SETVELOCITY }, { 0x00, 0x55 }, { 0x05, 0x18 }, { 0x09, 0x8B },
        { 0x0F, 0xD9 }, { 0x18, 0x83 }, { 0x1A, 0xE4 }, { 0x22, 0x45 },
        { 0x2B, 0x51 }, { 0x2C, 0xE8 }, { 0x32, 0xC2 }, { 0x33, 0x14 }
    }
};

SOOVPA<14> CDirectSoundVoice_SetDopplerFactor_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETDOPPLERFACTOR, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x48 }, { 0x1D, 0x80 },
        { 0x1F, 0x78 }, { 0x20, 0x80 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

SOOVPA<12> CDirectSoundBuffer_SetDopplerFactor_1_0_5233 =
{
    0, 12, XREF_DS5233_BUF_SETDOPPLERFACTOR, 1,
    {
        { 0x3A, XREF_DS5233_VOICE_SETDOPPLERFACTOR }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0xD9 }, { 0x2B, 0x0C }, { 0x30, 0x14 }, { 0x32, 0xD9 },
        { 0x38, 0x14 }, { 0x39, 0xE8 }, { 0x53, 0xC2 }, { 0x54, 0x0C }
    }
};

SOOVPA<13> IDirectSoundBuffer_SetDopplerFactor_1_0_5233 =
{
    0, 13, -1, 1,
    {
        { 0x1D, XREF_DS5233_BUF_SETDOPPLERFACTOR }, { 0x00, 0xFF }, { 0x03, 0x0C }, { 0x04, 0xD9 },
        { 0x07, 0x0C }, { 0x0C, 0x51 }, { 0x0F, 0xD9 }, { 0x12, 0x83 },
        { 0x14, 0xE4 }, { 0x1B, 0x51 }, { 0x1C, 0xE8 }, { 0x21, 0xC2 },
        { 0x22, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetI3DL2Source_1_0_5233 =
{
    0, 14, XREF_DS5233_VOICE_SETI3DL2SOURCE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x11, 0x56 },
        { 0x14, 0x89 }, { 0x16, 0x4C }, { 0x25, 0x50 }, { 0x34, 0x54 },
        { 0x43, 0x58 }, { 0x52, 0x5C }, { 0x61, 0x60 }, { 0x70, 0x64 },
        { 0xAC, 0xC2 }, { 0xAD, 0x0C }
    }
};

SOOVPA<11> CDirectSoundBuffer_SetI3DL2Source_1_0_5233 =
{
    0, 11, XREF_DS5233_BUF_SETI3DL2SOURCE, 1,
    {
        { 0x36, XREF_DS5233_VOICE_SETI3DL2SOURCE }, { 0x00, 0x56 }, { 0x01, 0xE8 }, { 0x10, 0x74 },
        { 0x28, 0x57 }, { 0x2C, 0x14 }, { 0x30, 0x14 }, { 0x34, 0x14 },
        { 0x35, 0xE8 }, { 0x4F, 0xC2 }, { 0x50, 0x0C }
    }
};

SOOVPA<11> IDirectSoundBuffer_SetI3DL2Source_1_0_5233 =
{
    0, 11, -1, 1,
    {
        { 0x19, XREF_DS5233_BUF_SETI3DL2SOURCE }, { 0x00, 0x8B }, { 0x07, 0x0C }, { 0x0D, 0x0C },
        { 0x0E, 0x83 }, { 0x10, 0xE4 }, { 0x12, 0xD9 }, { 0x17, 0x51 },
        { 0x18, 0xE8 }, { 0x1D, 0xC2 }, { 0x1E, 0x0C }
    }
};

OOVPATable DSound_1_0_5233[] = {
    { (OOVPA*)&CDirectSoundVoice_SetVelocity_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetVelocity) },
    { (OOVPA*)&CDirectSoundBuffer_SetVelocity_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetVelocity) },
    { (OOVPA*)&IDirectSoundBuffer_SetVelocity_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dVector DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dVector) },
    { (OOVPA*)&CDirectSoundVoice_SetDopplerFactor_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetDopplerFactor) },
    { (OOVPA*)&CDirectSoundBuffer_SetDopplerFactor_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetDopplerFactor) },
    { (OOVPA*)&IDirectSoundBuffer_SetDopplerFactor_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dParam) },
    { (OOVPA*)&CDirectSoundVoice_SetI3DL2Source_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetI3DL2Source) },
    { (OOVPA*)&CDirectSoundBuffer_SetI3DL2Source_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetI3DL2Source) },
    { (OOVPA*)&IDirectSoundBuffer_SetI3DL2Source_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetI3DL2Source DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetI3DL2Source) },
    { (OOVPA*)&CDirectSoundBuffer_SetCurrentPositionT_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetCurrentPositionT) },
    { (OOVPA*)&CDirectSoundBuffer_SetCurrentPosition_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetCurrentPosition) },
    { (OOVPA*)&IDirectSoundBuffer8_SetCurrentPosition_1_0_5849, XTL::EmuIDirectSoundBuffer8_SetCurrentPosition DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetCurrentPosition) },
    { (OOVPA*)&CDirectSoundBuffer_SetLoopRegion_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetLoopRegion) },
    { (OOVPA*)&IDirectSoundBuffer8_SetLoopRegion_1_0_5849, XTL::EmuIDirectSoundBuffer8_SetLoopRegion DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetLoopRegion) },
    { (OOVPA*)&CDirectSoundVoice_SetMaxDistance_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetMaxDistance) },
    { (OOVPA*)&CDirectSoundBuffer_SetMaxDistance_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetMaxDistance) },
    { (OOVPA*)&IDirectSoundBuffer_SetMaxDistance_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dParam) },
    { (OOVPA*)&CDirectSoundVoice_SetMinDistance_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetMinDistance) },
    { (OOVPA*)&CDirectSoundBuffer_SetMinDistance_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetMinDistance) },
    { (OOVPA*)&IDirectSoundBuffer_SetMinDistance_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dParam) },
    { (OOVPA*)&CDirectSoundVoice_SetMode_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetMode) },
    { (OOVPA*)&CDirectSoundBuffer_SetMode_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetMode) },
    { (OOVPA*)&IDirectSoundBuffer_SetMode_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dParam) },
    { (OOVPA*)&CDirectSoundVoice_SetPosition_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetPosition) },
    { (OOVPA*)&CDirectSoundBuffer_SetPosition_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetPosition) },
    { (OOVPA*)&IDirectSoundBuffer_SetPosition_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dVector DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dVector) },
    { (OOVPA*)&CDirectSoundVoice_SetRolloffFactor_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetRolloffFactor) },
    { (OOVPA*)&CDirectSoundBuffer_SetRolloffFactor_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetRolloffFactor) },
    { (OOVPA*)&IDirectSoundBuffer_SetRolloffFactor_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam DSOUND_5233_TRACE_NAME(EmuCDirectSoundBuffer_SetDeferred3dParam) },
    { (OOVPA*)&CDirectSoundVoice_SetConeAngles_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetConeAngles) },
    { (OOVPA*)&CDirectSoundBuffer_SetConeAngles_1_0_5233, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetConeAngles) },
    { (OOVPA*)&IDirectSoundBuffer_SetConeAngles_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetConeAngles DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetConeAngles) },
    { (OOVPA*)&CDirectSoundVoice_SetFrequency_1_0_5558, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetFrequency) },
    { (OOVPA*)&CDirectSoundBuffer_SetFrequency_1_0_5558, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetFrequency) },
    { (OOVPA*)&IDirectSoundBuffer_SetFrequency_1_0_5558, XTL::EmuIDirectSoundBuffer8_SetFrequency DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetFrequency) },
    { (OOVPA*)&DirectSoundCreate_1_0_5849, XTL::EmuDirectSoundCreate DSOUND_5233_TRACE_NAME(EmuDirectSoundCreate) },
    { (OOVPA*)&CDirectSound_CreateSoundBuffer_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSound_CreateSoundBuffer) },
    { (OOVPA*)&CDirectSound_CreateSoundStream_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSound_CreateSoundStream) },
    { (OOVPA*)&DirectSoundCreateStream_1_0_5849, XTL::EmuDirectSoundCreateStream DSOUND_5233_TRACE_NAME(EmuDirectSoundCreateStream) },
    { (OOVPA*)&DirectSoundDoWork_1_0_5849, XTL::EmuDirectSoundDoWork DSOUND_5233_TRACE_NAME(EmuDirectSoundDoWork) },
    { (OOVPA*)&IDirectSoundBuffer_Release_1_0_4627, XTL::EmuIDirectSoundBuffer8_Release DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_Release) },
    { (OOVPA*)&IDirectSound8_DownloadEffectsImage_1_0_5849, XTL::EmuIDirectSound8_DownloadEffectsImage DSOUND_5233_TRACE_NAME(EmuIDirectSound8_DownloadEffectsImage) },
    { (OOVPA*)&CDirectSound_SetI3DL2Listener_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetI3DL2Listener) },
    { (OOVPA*)&IDirectSound8_SetI3DL2Listener_1_0_4627, XTL::EmuIDirectSound8_SetI3DL2Listener DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetI3DL2Listener) },
    { (OOVPA*)&IDirectSound8_SetOrientation_1_0_5849, XTL::EmuIDirectSound8_SetOrientation DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetOrientation) },
    { (OOVPA*)&CDirectSound_SetDistanceFactorA_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetDistanceFactor) },
    { (OOVPA*)&IDirectSound8_SetDistanceFactor_1_0_4627, XTL::EmuIDirectSound8_SetDistanceFactor DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetDistanceFactor) },
    { (OOVPA*)&CDirectSound_SetRolloffFactor_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetRolloffFactor) },
    { (OOVPA*)&IDirectSound8_SetRolloffFactor_1_0_4627, XTL::EmuIDirectSound8_SetRolloffFactor DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetRolloffFactor) },
    { (OOVPA*)&CDirectSound_SetDopplerFactor_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetDopplerFactor) },
    { (OOVPA*)&IDirectSound8_SetDopplerFactor_1_0_4627, XTL::EmuIDirectSound8_SetDopplerFactor DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetDopplerFactor) },
    { (OOVPA*)&CSetPosition_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetPosition) },
    { (OOVPA*)&IDirectSound_SetPosition_1_0_4627, XTL::EmuIDirectSound8_SetPosition DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetPosition) },
    { (OOVPA*)&CSetVelocity_1_0_4627, 0 DSOUND_5233_TRACE_NAME(CDirectSound_SetVelocity) },
    { (OOVPA*)&IDirectSound_SetVelocity_1_0_4627, XTL::EmuIDirectSound8_SetVelocity DSOUND_5233_TRACE_NAME(EmuIDirectSound8_SetVelocity) },
    { (OOVPA*)&CDirectSound_CommitDeferredSettings_1_0_4627, XTL::EmuCDirectSound_CommitDeferredSettings DSOUND_5233_TRACE_NAME(EmuCDirectSound_CommitDeferredSettings) },
    { (OOVPA*)&CDirectSoundStream_FlushExI_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundStream_FlushExI) },
    { (OOVPA*)&IDirectSoundStream_FlushEx_1_0_5849, XTL::EmuIDirectSoundStream_FlushEx DSOUND_5233_TRACE_NAME(EmuIDirectSoundStream_FlushEx) },
    { (OOVPA*)&CMcpxStream_Pause_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CMcpxStream_Pause) },
    { (OOVPA*)&CDirectSoundStream_Pause_1_0_5849, XTL::EmuCDirectSoundStream_Pause DSOUND_5233_TRACE_NAME(EmuCDirectSoundStream_Pause) },
    { (OOVPA*)&CDirectSoundBuffer_SetVolumeT_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetVolumeT) },
    // Two-argument stream setters share a wrapper. Match the voice callee first.
    { (OOVPA*)&CDirectSoundVoice_SetHeadroom_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetHeadroom) },
    { (OOVPA*)&CDirectSoundStream_SetHeadroom_1_0_5849, XTL::EmuIDirectSoundStream_SetHeadroom DSOUND_5233_TRACE_NAME(EmuIDirectSoundStream_SetHeadroom) },
    { (OOVPA*)&CMcpxVoiceClient_SetEG_1_0_5558, 0 DSOUND_5233_TRACE_NAME(CMcpxVoiceClient_SetEG) },
    { (OOVPA*)&CDirectSoundVoice_SetEG_1_0_5558, 0 DSOUND_5233_TRACE_NAME(CDirectSoundVoice_SetEG) },
    { (OOVPA*)&CDirectSoundStream_SetEG_1_0_5233, XTL::EmuIDirectSoundStream_SetEG DSOUND_5233_TRACE_NAME(EmuIDirectSoundStream_SetEG) },
    { (OOVPA*)&CDirectSoundStream_SetVolume_1_0_5849, XTL::EmuCDirectSoundStream_SetVolume DSOUND_5233_TRACE_NAME(EmuCDirectSoundStream_SetVolume) },
    { (OOVPA*)&IDirectSound8_CreateSoundBuffer_1_0_5849, XTL::EmuIDirectSound8_CreateSoundBuffer DSOUND_5233_TRACE_NAME(EmuIDirectSound8_CreateSoundBuffer) },
    { (OOVPA*)&CDirectSoundBuffer_SetBufferData_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetBufferData) },
    { (OOVPA*)&IDirectSoundBuffer8_SetBufferData_1_0_5849, XTL::EmuIDirectSoundBuffer8_SetBufferData DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetBufferData) },
    { (OOVPA*)&CDirectSoundBuffer_SetVolume_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_SetVolume) },
    { (OOVPA*)&IDirectSoundBuffer8_SetVolume_1_0_5849, XTL::EmuIDirectSoundBuffer8_SetVolume DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_SetVolume) },
    { (OOVPA*)&CDirectSoundBuffer_PlayT_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_PlayT) },
    { (OOVPA*)&CDirectSoundBuffer_Play_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_Play) },
    { (OOVPA*)&IDirectSoundBuffer8_Play_1_0_5849, XTL::EmuIDirectSoundBuffer8_Play DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_Play) },
    { (OOVPA*)&CDirectSoundBuffer_Stop_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_Stop) },
    { (OOVPA*)&IDirectSoundBuffer8_Stop_1_0_5849, XTL::EmuIDirectSoundBuffer8_Stop DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_Stop) },
    // The four-argument thunks share a body. Resolve the StopEx callee first.
    { (OOVPA*)&CDirectSoundBuffer_StopEx_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_StopEx) },
    { (OOVPA*)&IDirectSoundBuffer_StopEx_1_0_5849, XTL::EmuIDirectSoundBuffer8_StopEx DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_StopEx) },
    { (OOVPA*)&CDirectSoundBuffer_GetStatusT_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_GetStatusT) },
    { (OOVPA*)&CDirectSoundBuffer_GetStatus_1_0_5849, 0 DSOUND_5233_TRACE_NAME(CDirectSoundBuffer_GetStatus) },
    { (OOVPA*)&IDirectSoundBuffer8_GetStatus_1_0_5849, XTL::EmuIDirectSoundBuffer8_GetStatus DSOUND_5233_TRACE_NAME(EmuIDirectSoundBuffer8_GetStatus) }
};

#undef DSOUND_5233_TRACE_NAME

uint32 DSound_1_0_5233_SIZE = sizeof(DSound_1_0_5233);
