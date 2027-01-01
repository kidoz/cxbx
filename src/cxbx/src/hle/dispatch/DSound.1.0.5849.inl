// Generated from XDK 5849 dsound.lib (tools/oovpa/gen_oovpa.py); each
// signature verified unique across the hle_resolve probe image and every
// title XBE in-repo. This v1 table carries only the functions whose library
// code is DISTINCT: the thin per-setter wrappers (SetDistanceFactor /
// SetRolloffFactor / SetDopplerFactor / SetPosition / SetVelocity /
// SetI3DL2Listener / SetMixBinHeadroom / CommitDeferredSettings, and the
// DirectSoundCreateBuffer / DirectSoundCreateStream pair) are byte-identical
// to each other outside their relocated call target, so plain (offset, value)
// signatures cannot tell them apart -- distinguishing them needs XRef
// signatures (locate the distinct internal CDirectSound_* the wrapper calls,
// then match the wrapper's rel32 against it), the mechanism the 4627 table
// uses. The hle_resolve probe documents exactly which functions resolve.

// _DirectSoundCreate@12 (dsound.lib 5849, 71 bytes)
SOOVPA<8> DirectSoundCreate_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x0B, 0x0F },
        { 0x12, 0xE8 },
        { 0x1E, 0x45 },
        { 0x28, 0xC9 },
        { 0x32, 0x74 },
        { 0x3A, 0x15 },
        { 0x46, 0x00 }
    }
};

// _IDirectSound_CreateSoundBuffer@16 (dsound.lib 5849, 36 bytes;
// call@0x1C -> XREF_DS5849_CREATESOUNDBUFFER). The byte-only form also
// matched across the tail of an adjacent thin wrapper at 0x0027A2F2 in
// Samurai Shodown V, corrupting the next function when the hook was written.
SOOVPA<9> IDirectSound8_CreateSoundBuffer_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x1D, XREF_DS5849_CREATESOUNDBUFFER },
        { 0x00, 0xFF },
        { 0x05, 0x44 },
        { 0x0A, 0x24 },
        { 0x0F, 0x74 },
        { 0x14, 0xF8 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x23, 0x00 }
    }
};

// _IDirectSound_SetOrientation@32 (dsound.lib 5849, 74 bytes)
SOOVPA<8> IDirectSound8_SetOrientation_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x0A, 0x45 },
        { 0x14, 0xC8 },
        { 0x1F, 0xF7 },
        { 0x29, 0x0C },
        { 0x34, 0x45 },
        { 0x3E, 0x1C },
        { 0x49, 0x00 }
    }
};

// _IDirectSound_DownloadEffectsImage@20 (dsound.lib 5849, 39 bytes)
SOOVPA<8> IDirectSound8_DownloadEffectsImage_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x05, 0x18 },
        { 0x0A, 0x75 },
        { 0x10, 0x10 },
        { 0x15, 0x75 },
        { 0x1B, 0x23 },
        { 0x1E, 0xE8 },
        { 0x26, 0x00 }
    }
};

// ?CreateSoundBuffer@CDirectSound@DirectSound@@QAGJPBU_DSBUFFERDESC@@PAPAUIDirectSoundBuffer@@PAUIUnknown@@@Z (dsound.lib, 156 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_CreateSoundBuffer_1_0_5849 =
{
    0, 8, XREF_DS5849_CREATESOUNDBUFFER, 0,
    {
        { 0x00, 0x53 },
        { 0x16, 0x74 },
        { 0x2C, 0xE8 },
        { 0x42, 0xF8 },
        { 0x58, 0xFF },
        { 0x6E, 0x83 },
        { 0x84, 0x08 },
        { 0x9B, 0x00 }
    }
};

// _DirectSoundCreateBuffer@8 (dsound.lib, 87 bytes; call@0x2F -> XREF_DS5849_CREATESOUNDBUFFER)
SOOVPA<9> DirectSoundCreateBuffer_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x2F, XREF_DS5849_CREATESOUNDBUFFER },
        { 0x00, 0x55 },
        { 0x0B, 0xE8 },
        { 0x17, 0xE8 },
        { 0x24, 0x10 },
        { 0x33, 0x8B },
        { 0x3D, 0x50 },
        { 0x49, 0x15 },
        { 0x56, 0x00 }
    }
};

// ?CreateSoundStream@CDirectSound@DirectSound@@QAGJPBU_DSSTREAMDESC@@PAPAUIDirectSoundStream@@PAUIUnknown@@@Z (dsound.lib, 145 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_CreateSoundStream_1_0_5849 =
{
    0, 8, XREF_DS5849_CREATESOUNDSTREAM, 0,
    {
        { 0x00, 0x53 },
        { 0x14, 0x3B },
        { 0x29, 0x62 },
        { 0x3C, 0xE8 },
        { 0x52, 0x0E },
        { 0x66, 0x7C },
        { 0x7B, 0xDB },
        { 0x90, 0x00 }
    }
};

// _IDirectSound_CreateSoundStream@16 (dsound.lib, 36 bytes;
// call@0x1D -> XREF_DS5849_CREATESOUNDSTREAM)
SOOVPA<14> IDirectSound8_CreateSoundStream_1_0_5849 =
{
    0, 14, -1, 1,
    {
        { 0x1D, XREF_DS5849_CREATESOUNDSTREAM },
        { 0x00, 0xFF },
        { 0x02, 0x24 },
        { 0x05, 0x44 },
        { 0x08, 0xFF },
        { 0x0B, 0x10 },
        { 0x0E, 0xFF },
        { 0x11, 0x10 },
        { 0x14, 0xF8 },
        { 0x17, 0x1B },
        { 0x1A, 0xC8 },
        { 0x1C, 0xE8 },
        { 0x21, 0xC2 },
        { 0x23, 0x00 }
    }
};

// _DirectSoundCreateStream@8 (dsound.lib, 87 bytes; call@0x2F -> XREF_DS5849_CREATESOUNDSTREAM)
SOOVPA<9> DirectSoundCreateStream_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x2F, XREF_DS5849_CREATESOUNDSTREAM },
        { 0x00, 0x55 },
        { 0x0B, 0xE8 },
        { 0x17, 0xE8 },
        { 0x24, 0x10 },
        { 0x33, 0x8B },
        { 0x3D, 0x50 },
        { 0x49, 0x15 },
        { 0x56, 0x00 }
    }
};

// ?SetI3DL2Listener@CDirectSound@DirectSound@@QAGJPBU_DSI3DL2LISTENER@@K@Z (dsound.lib, 264 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetI3DL2Listener_1_0_5849 =
{
    0, 8, XREF_DS5849_SETI3DL2LISTENER, 0,
    {
        { 0x00, 0x56 },
        { 0x24, 0x05 },
        { 0x48, 0x4C },
        { 0x6D, 0x59 },
        { 0x91, 0x59 },
        { 0xB6, 0x24 },
        { 0xDA, 0x08 },
        { 0xFC, 0x15 }
    }
};

// _IDirectSound_SetI3DL2Listener@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_SETI3DL2LISTENER)
SOOVPA<9> IDirectSound8_SetI3DL2Listener_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x19, XREF_DS5849_SETI3DL2LISTENER },
        { 0x00, 0x8B },
        { 0x04, 0xFF },
        { 0x08, 0x8B },
        { 0x0D, 0x0C },
        { 0x11, 0xF7 },
        { 0x16, 0xC8 },
        { 0x18, 0xE8 },
        { 0x1F, 0x00 }
    }
};

// ?SetMixBinHeadroom@CDirectSound@DirectSound@@QAGJKK@Z (dsound.lib, 95 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<13> CDirectSound_SetMixBinHeadroom_1_0_5849 =
{
    0, 13, XREF_DS5849_SETMIXBINHEADROOM, 0,
    {
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0F, 0xF0 },
        { 0x16, 0x68 },
        { 0x21, 0xB8 },
        { 0x27, 0x33 },
        { 0x2F, 0x0C },
        { 0x36, 0x24 },
        { 0x3E, 0x8B },
        { 0x46, 0x85 },
        { 0x4C, 0x68 },
        { 0x57, 0x8B },
        { 0x5E, 0x00 }
    }
};

// _IDirectSound_SetMixBinHeadroom@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_SETMIXBINHEADROOM)
SOOVPA<14> IDirectSound8_SetMixBinHeadroom_1_0_5849 =
{
    0, 14, -1, 1,
    {
        { 0x19, XREF_DS5849_SETMIXBINHEADROOM },
        { 0x00, 0x8B },
        { 0x02, 0x24 },
        { 0x05, 0x74 },
        { 0x07, 0x0C },
        { 0x0A, 0xFF },
        { 0x0C, 0x24 },
        { 0x0F, 0xC0 },
        { 0x12, 0xD9 },
        { 0x14, 0xC9 },
        { 0x17, 0x51 },
        { 0x18, 0xE8 },
        { 0x1D, 0xC2 },
        { 0x1F, 0x00 }
    }
};

// ?SetDistanceFactor@CDirectSound@DirectSound@@QAGJMK@Z (dsound.lib, 95 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetDistanceFactor_1_0_5849 =
{
    0, 8, XREF_DS5849_SETDISTANCEFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x68 },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

// _IDirectSound_SetDistanceFactor@12 (dsound.lib, 36 bytes; call@0x1D -> XREF_DS5849_SETDISTANCEFACTOR)
SOOVPA<9> IDirectSound8_SetDistanceFactor_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x1D, XREF_DS5849_SETDISTANCEFACTOR },
        { 0x00, 0xFF },
        { 0x05, 0x44 },
        { 0x0A, 0x24 },
        { 0x0F, 0xD9 },
        { 0x14, 0xF8 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x23, 0x00 }
    }
};

// ?SetRolloffFactor@CDirectSound@DirectSound@@QAGJMK@Z (dsound.lib, 95 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetRolloffFactor_1_0_5849 =
{
    0, 8, XREF_DS5849_SETROLLOFFFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x6C },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

// _IDirectSound_SetRolloffFactor@12 (dsound.lib, 36 bytes; call@0x1D -> XREF_DS5849_SETROLLOFFFACTOR)
SOOVPA<9> IDirectSound8_SetRolloffFactor_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x1D, XREF_DS5849_SETROLLOFFFACTOR },
        { 0x00, 0xFF },
        { 0x05, 0x44 },
        { 0x0A, 0x24 },
        { 0x0F, 0xD9 },
        { 0x14, 0xF8 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x23, 0x00 }
    }
};

// ?SetDopplerFactor@CDirectSound@DirectSound@@QAGJMK@Z (dsound.lib, 95 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetDopplerFactor_1_0_5849 =
{
    0, 8, XREF_DS5849_SETDOPPLERFACTOR, 0,
    {
        { 0x00, 0x56 },
        { 0x0D, 0x0F },
        { 0x1B, 0xFF },
        { 0x28, 0x8B },
        { 0x35, 0x70 },
        { 0x43, 0x06 },
        { 0x4E, 0x68 },
        { 0x5E, 0x00 }
    }
};

// _IDirectSound_SetDopplerFactor@12 (dsound.lib, 36 bytes; call@0x1D -> XREF_DS5849_SETDOPPLERFACTOR)
SOOVPA<9> IDirectSound8_SetDopplerFactor_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x1D, XREF_DS5849_SETDOPPLERFACTOR },
        { 0x00, 0xFF },
        { 0x05, 0x44 },
        { 0x0A, 0x24 },
        { 0x0F, 0xD9 },
        { 0x14, 0xF8 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x23, 0x00 }
    }
};

// ?SetPosition@CDirectSound@DirectSound@@QAGJMMMK@Z (dsound.lib, 115 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetPosition_1_0_5849 =
{
    0, 8, XREF_DS5849_SETPOSITION, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0x0F },
        { 0x1F, 0x15 },
        { 0x30, 0x08 },
        { 0x41, 0x3C },
        { 0x51, 0x45 },
        { 0x61, 0x68 },
        { 0x72, 0x00 }
    }
};

// _IDirectSound_SetPosition@20 (dsound.lib, 53 bytes; call@0x2D -> XREF_DS5849_SETPOSITION)
SOOVPA<9> IDirectSound8_SetPosition_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x2D, XREF_DS5849_SETPOSITION },
        { 0x00, 0x55 },
        { 0x07, 0x45 },
        { 0x0E, 0x0C },
        { 0x16, 0x45 },
        { 0x1D, 0xD9 },
        { 0x25, 0xC9 },
        { 0x2C, 0xE8 },
        { 0x34, 0x00 }
    }
};

// ?SetVelocity@CDirectSound@DirectSound@@QAGJMMMK@Z (dsound.lib, 115 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_SetVelocity_1_0_5849 =
{
    0, 8, XREF_DS5849_SETVELOCITY, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0x0F },
        { 0x1F, 0x15 },
        { 0x30, 0x08 },
        { 0x41, 0x48 },
        { 0x51, 0x45 },
        { 0x61, 0x68 },
        { 0x72, 0x00 }
    }
};

// _IDirectSound_SetVelocity@20 (dsound.lib, 53 bytes; call@0x2D -> XREF_DS5849_SETVELOCITY)
SOOVPA<9> IDirectSound8_SetVelocity_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x2D, XREF_DS5849_SETVELOCITY },
        { 0x00, 0x55 },
        { 0x07, 0x45 },
        { 0x0E, 0x0C },
        { 0x16, 0x45 },
        { 0x1D, 0xD9 },
        { 0x25, 0xC9 },
        { 0x2C, 0xE8 },
        { 0x34, 0x00 }
    }
};

// ?CommitDeferredSettings@CDirectSound@DirectSound@@QAGJXZ (dsound.lib, 154 bytes)
// XRef-save signature: locates the internal so the identical
// thin wrappers below can be told apart by their call target.
SOOVPA<8> CDirectSound_CommitDeferredSettingsI_1_0_5849 =
{
    0, 8, XREF_DS5849_COMMITDEFERRED, 0,
    {
        { 0x00, 0x55 },
        { 0x15, 0xFC },
        { 0x2B, 0x80 },
        { 0x41, 0x83 },
        { 0x57, 0xEB },
        { 0x6D, 0x89 },
        { 0x83, 0xFC },
        { 0x99, 0x00 }
    }
};

// _IDirectSound_CommitDeferredSettings@4 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_COMMITDEFERRED)
SOOVPA<9> CDirectSound_CommitDeferredSettings_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x11, XREF_DS5849_COMMITDEFERRED },
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x06, 0x83 },
        { 0x09, 0xF7 },
        { 0x0D, 0x23 },
        { 0x10, 0xE8 },
        { 0x15, 0xC2 },
        { 0x17, 0x00 }
    }
};

// ?SetBufferData@CDirectSoundBuffer@DirectSound@@QAGJPAXK@Z (dsound.lib, 174 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_SetBufferData_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_SETBUFFERDATA, 0,
    {
        { 0x00, 0x55 },
        { 0x18, 0x45 },
        { 0x31, 0x3B },
        { 0x4A, 0x08 },
        { 0x62, 0x75 },
        { 0x79, 0xE8 },
        { 0x94, 0x83 },
        { 0xAD, 0x00 }
    }
};

// _IDirectSoundBuffer_SetBufferData@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_BUF_SETBUFFERDATA)
SOOVPA<9> IDirectSoundBuffer8_SetBufferData_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x19, XREF_DS5849_BUF_SETBUFFERDATA },
        { 0x00, 0x8B },
        { 0x04, 0xFF },
        { 0x08, 0x8B },
        { 0x0D, 0x0C },
        { 0x11, 0xF7 },
        { 0x16, 0xC8 },
        { 0x18, 0xE8 },
        { 0x1F, 0x00 }
    }
};

// ?Play@CMcpxBuffer@DirectSound@@QAEJK@Z (dsound.lib, 176 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_PlayT_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_PLAY_T, 0,
    {
        { 0x00, 0x53 },
        { 0x19, 0x04 },
        { 0x32, 0xF6 },
        { 0x4B, 0x00 },
        { 0x64, 0x12 },
        { 0x7D, 0x53 },
        { 0x96, 0x00 },
        { 0xAF, 0x00 }
    }
};

// ?Play@CDirectSoundBuffer@DirectSound@@QAGJKKK@Z (dsound.lib, 81 bytes; call@0x35 ?Play@CMcpxBuffer@DirectSound@@QAEJK@Z -> XREF_DS5849_BUF_PLAY_T)
// XRef chain level: saved to XREF_DS5849_BUF_PLAY, discriminated by callee.
SOOVPA<9> CDirectSoundBuffer_Play_1_0_5849 =
{
    0, 9, XREF_DS5849_BUF_PLAY, 1,
    {
        { 0x35, XREF_DS5849_BUF_PLAY_T },
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x22, 0x05 },
        { 0x2D, 0x48 },
        { 0x39, 0x85 },
        { 0x44, 0xFF },
        { 0x50, 0x00 }
    }
};

// _IDirectSoundBuffer_Play@16 (dsound.lib, 36 bytes; call@0x1D -> XREF_DS5849_BUF_PLAY)
SOOVPA<9> IDirectSoundBuffer8_Play_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x1D, XREF_DS5849_BUF_PLAY },
        { 0x00, 0xFF },
        { 0x05, 0x44 },
        { 0x0A, 0x24 },
        { 0x0F, 0x74 },
        { 0x14, 0xE4 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x23, 0x00 }
    }
};

// ?Stop@CDirectSoundBuffer@DirectSound@@QAGJXZ (dsound.lib, 79 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_Stop_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_STOP, 0,
    {
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x21, 0xB8 },
        { 0x2C, 0x8B },
        { 0x37, 0x85 },
        { 0x42, 0xFF },
        { 0x4E, 0x00 }
    }
};

// Image-derived from Samurai Shodown V @ 0x00280C33 (?Play@CMcpxBuffer@@QAEJK@Z).
// The 5849 LTCG build flattened the public Play chain: callers reach this
// thiscall body through vtables while the XRef-consuming public-entry
// signatures miss the LTCG bodies. Hooked via the EmuMcpxBuffer_Play shim.
SOOVPA<8> CMcpxBuffer_Play_LTCG_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x56 },
        { 0x20, 0xE8 },
        { 0x48, 0x5F },
        { 0x6D, 0x8A },
        { 0x91, 0x66 },
        { 0xB4, 0x08 },
        { 0xDC, 0x00 },
        { 0xFF, 0x83 }
    }
};

// Image-derived from Samurai Shodown V @ 0x00280C7E (the state-gated Play
// variant; plays only when the buffer state byte reads 3). Hooked via the
// EmuMcpxBuffer_PlayStateGated shim.
SOOVPA<8> CMcpxBuffer_PlayStateGated_LTCG_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x8A },
        { 0x24, 0x12 },
        { 0x48, 0x03 },
        { 0x69, 0x08 },
        { 0x91, 0x00 },
        { 0xB6, 0xFC },
        { 0xD6, 0x0D },
        { 0xFF, 0x88 }
    }
};

// Image-derived from Samurai Shodown V @ 0x00280C9C (?Stop@CMcpxBuffer@@QAEJK@Z),
// same flattened-chain rationale as the Play pair. Hooked via the
// EmuMcpxBuffer_Stop shim.
SOOVPA<8> CMcpxBuffer_Stop_LTCG_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x53 },
        { 0x24, 0x66 },
        { 0x48, 0x00 },
        { 0x73, 0x00 },
        { 0x91, 0x8B },
        { 0xB6, 0x0A },
        { 0xDA, 0x8B },
        { 0xFF, 0x7C }
    }
};

// _IDirectSoundBuffer_Stop@4 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_BUF_STOP)
SOOVPA<9> IDirectSoundBuffer8_Stop_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x11, XREF_DS5849_BUF_STOP },
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x06, 0x83 },
        { 0x09, 0xF7 },
        { 0x0D, 0x23 },
        { 0x10, 0xE8 },
        { 0x15, 0xC2 },
        { 0x17, 0x00 }
    }
};

// ?SetPlayRegion@CDirectSoundBuffer@DirectSound@@QAGJKK@Z (dsound.lib, 128 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_SetPlayRegion_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_SETPLAYREGION, 0,
    {
        { 0x00, 0x55 },
        { 0x12, 0xF8 },
        { 0x24, 0xB8 },
        { 0x36, 0x56 },
        { 0x48, 0x00 },
        { 0x5A, 0xE8 },
        { 0x6C, 0x0B },
        { 0x7F, 0x00 }
    }
};

// _IDirectSoundBuffer_SetPlayRegion@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_BUF_SETPLAYREGION)
SOOVPA<9> IDirectSoundBuffer8_SetPlayRegion_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x19, XREF_DS5849_BUF_SETPLAYREGION },
        { 0x00, 0x8B },
        { 0x04, 0xFF },
        { 0x08, 0x8B },
        { 0x0D, 0x0C },
        { 0x11, 0xF7 },
        { 0x16, 0xC8 },
        { 0x18, 0xE8 },
        { 0x1F, 0x00 }
    }
};

// ?SetLoopRegion@CDirectSoundBuffer@DirectSound@@QAGJKK@Z (dsound.lib, 133 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_SetLoopRegion_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_SETLOOPREGION, 0,
    {
        { 0x00, 0x55 },
        { 0x12, 0xF8 },
        { 0x25, 0x05 },
        { 0x38, 0x75 },
        { 0x4B, 0x00 },
        { 0x5E, 0x89 },
        { 0x71, 0x0B },
        { 0x84, 0x00 }
    }
};

// _IDirectSoundBuffer_SetLoopRegion@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_BUF_SETLOOPREGION)
SOOVPA<9> IDirectSoundBuffer8_SetLoopRegion_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x19, XREF_DS5849_BUF_SETLOOPREGION },
        { 0x00, 0x8B },
        { 0x04, 0xFF },
        { 0x08, 0x8B },
        { 0x0D, 0x0C },
        { 0x11, 0xF7 },
        { 0x16, 0xC8 },
        { 0x18, 0xE8 },
        { 0x1F, 0x00 }
    }
};

// ?SetVolume@CDirectSoundVoice@DirectSound@@QAGJJ@Z (dsound.lib, 28 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_SetVolumeT_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_SETVOLUME_T, 0,
    {
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x07, 0x8B },
        { 0x0B, 0x2B },
        { 0x0F, 0x50 },
        { 0x13, 0x0C },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

// ?SetVolume@CDirectSoundBuffer@DirectSound@@QAGJJ@Z (dsound.lib, 78 bytes; call@0x32 ?SetVolume@CDirectSoundVoice@DirectSound@@QAGJJ@Z -> XREF_DS5849_BUF_SETVOLUME_T)
// XRef chain level: saved to XREF_DS5849_BUF_SETVOLUME, discriminated by callee.
SOOVPA<9> CDirectSoundBuffer_SetVolume_1_0_5849 =
{
    0, 9, XREF_DS5849_BUF_SETVOLUME, 1,
    {
        { 0x32, XREF_DS5849_BUF_SETVOLUME_T },
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x21, 0xB8 },
        { 0x2C, 0x10 },
        { 0x37, 0xF6 },
        { 0x42, 0x15 },
        { 0x4D, 0x00 }
    }
};

// ?SetVolume@CDirectSoundStream@DirectSound@@QAGJJ@Z
// (dsound.lib 5849, 78 bytes; call@0x36 -> voice SetVolume).
SOOVPA<17> CDirectSoundStream_SetVolume_1_0_5849 =
{
    0, 17, -1, 1,
    {
        { 0x36, XREF_DS5849_BUF_SETVOLUME_T },
        { 0x00, 0x56 },
        { 0x01, 0xE8 },
        { 0x0F, 0xF0 },
        { 0x10, 0x74 },
        { 0x11, 0x16 },
        { 0x12, 0x85 },
        { 0x13, 0xF6 },
        { 0x14, 0x74 },
        { 0x15, 0x0B },
        { 0x16, 0x68 },
        { 0x29, 0x44 },
        { 0x2E, 0x74 },
        { 0x33, 0x04 },
        { 0x35, 0xE8 },
        { 0x3D, 0xF8 },
        { 0x40, 0x68 }
    }
};

// _IDirectSoundBuffer_SetVolume@8 (dsound.lib, 28 bytes; call@0x15 -> XREF_DS5849_BUF_SETVOLUME)
SOOVPA<9> IDirectSoundBuffer8_SetVolume_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETVOLUME },
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x07, 0x08 },
        { 0x0B, 0xC0 },
        { 0x0F, 0x1B },
        { 0x13, 0x51 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

// ?SetCurrentPosition@CMcpxBuffer@DirectSound@@QAEJK@Z (dsound.lib, 246 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_SetCurrentPositionT_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_SETCURRENTPOS_T, 0,
    {
        { 0x00, 0x55 },
        { 0x23, 0xB7 },
        { 0x46, 0x03 },
        { 0x6A, 0x85 },
        { 0x8C, 0xC1 },
        { 0xAF, 0x05 },
        { 0xD2, 0xD2 },
        { 0xF5, 0x00 }
    }
};

// ?SetCurrentPosition@CDirectSoundBuffer@DirectSound@@QAGJK@Z (dsound.lib, 81 bytes; call@0x35 ?SetCurrentPosition@CMcpxBuffer@DirectSound@@QAEJK@Z -> XREF_DS5849_BUF_SETCURRENTPOS_T)
// XRef chain level: saved to XREF_DS5849_BUF_SETCURRENTPOS, discriminated by callee.
SOOVPA<9> CDirectSoundBuffer_SetCurrentPosition_1_0_5849 =
{
    0, 9, XREF_DS5849_BUF_SETCURRENTPOS, 1,
    {
        { 0x35, XREF_DS5849_BUF_SETCURRENTPOS_T },
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x22, 0x05 },
        { 0x2D, 0x48 },
        { 0x39, 0x85 },
        { 0x44, 0xFF },
        { 0x50, 0x00 }
    }
};

// _IDirectSoundBuffer_SetCurrentPosition@8 (dsound.lib, 28 bytes; call@0x15 -> XREF_DS5849_BUF_SETCURRENTPOS)
SOOVPA<9> IDirectSoundBuffer8_SetCurrentPosition_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETCURRENTPOS },
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x07, 0x08 },
        { 0x0B, 0xC0 },
        { 0x0F, 0x1B },
        { 0x13, 0x51 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

// ?GetCurrentPosition@CDirectSoundBuffer@DirectSound@@QAGJPAK0@Z (dsound.lib, 85 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_GetCurrentPosition_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_GETCURRENTPOS, 0,
    {
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x24, 0x00 },
        { 0x30, 0xFF },
        { 0x3D, 0x85 },
        { 0x48, 0xFF },
        { 0x54, 0x00 }
    }
};

// _IDirectSoundBuffer_GetCurrentPosition@12 (dsound.lib, 32 bytes; call@0x19 -> XREF_DS5849_BUF_GETCURRENTPOS)
SOOVPA<9> IDirectSoundBuffer8_GetCurrentPosition_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x19, XREF_DS5849_BUF_GETCURRENTPOS },
        { 0x00, 0x8B },
        { 0x04, 0xFF },
        { 0x08, 0x8B },
        { 0x0D, 0x0C },
        { 0x11, 0xF7 },
        { 0x16, 0xC8 },
        { 0x18, 0xE8 },
        { 0x1F, 0x00 }
    }
};

// ?Lock@CDirectSoundBuffer@DirectSound@@QAGJKKPAPAXPAK01K@Z (dsound.lib, 226 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_Lock_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_LOCK, 0,
    {
        { 0x00, 0x55 },
        { 0x20, 0x74 },
        { 0x40, 0x12 },
        { 0x60, 0x00 },
        { 0x80, 0x00 },
        { 0xA0, 0x18 },
        { 0xC0, 0x06 },
        { 0xE1, 0x00 }
    }
};

// _IDirectSoundBuffer_Lock@32 (dsound.lib, 48 bytes; call@0x28 -> XREF_DS5849_BUF_LOCK)
SOOVPA<9> IDirectSoundBuffer8_Lock_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x28, XREF_DS5849_BUF_LOCK },
        { 0x00, 0x55 },
        { 0x06, 0x8B },
        { 0x0D, 0xC8 },
        { 0x14, 0xFF },
        { 0x1A, 0x75 },
        { 0x21, 0x23 },
        { 0x27, 0xE8 },
        { 0x2F, 0x00 }
    }
};

// IDirectSoundBuffer::SetMixBins and IDirectSoundStream::SetMixBins.
//
// CDirectSoundVoice::SetMixBins is byte-identical to
// CDirectSoundVoice::SetMixBinVolumes: both are "push esi; ...; call the
// CDirectSoundVoiceSettings setter; ...; call the CMcpxVoiceClient method;
// pop esi; ret 8". Their 29-byte thunks cannot be told apart by bytes, so a
// chain starting there takes whichever twin comes first in the image. Each
// chain therefore starts at a byte-unique CMcpxVoiceClient method and climbs
// by call target: MCPX_ is the client method, VOICE_ the voice thunk,
// BUF_ the CDirectSoundBuffer wrapper.

// ?SetMixBins@CMcpxVoiceClient@DirectSound@@QAEJXZ
// (dsound.lib 5849, 193 bytes).
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<12> CMcpxVoiceClient_SetMixBins_1_0_5849 =
{
    0, 12, XREF_DS5849_MCPX_SETMIXBINS, 0,
    {
        { 0x00, 0x55 },
        { 0x10, 0xE8 },
        { 0x22, 0x14 },
        { 0x34, 0xCE },
        { 0x45, 0x10 },
        { 0x57, 0x56 },
        { 0x68, 0xFC },
        { 0x7A, 0x00 },
        { 0x8B, 0xFE },
        { 0x9D, 0xFE },
        { 0xAE, 0x42 },
        { 0xC0, 0xC3 }
    }
};

// ?SetMixBins@CDirectSoundVoice@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 29 bytes; call@0x15 -> MCPX voice client).
// XRef chain level: saved to XREF_DS5849_VOICE_SETMIXBINS, discriminated by callee.
SOOVPA<13> CDirectSoundVoice_SetMixBins_1_0_5849 =
{
    0, 13, XREF_DS5849_VOICE_SETMIXBINS, 1,
    {
        { 0x15, XREF_DS5849_MCPX_SETMIXBINS },
        { 0x00, 0x56 },
        { 0x01, 0x8B },
        { 0x02, 0x74 },
        { 0x03, 0x24 },
        { 0x05, 0xFF },
        { 0x07, 0x24 },
        { 0x0A, 0x4E },
        { 0x0C, 0xE8 },
        { 0x11, 0x8B },
        { 0x14, 0xE8 },
        { 0x19, 0x5E },
        { 0x1C, 0x00 }
    }
};

// ?SetMixBins@CDirectSoundBuffer@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> voice SetMixBins).
// XRef chain level: saved to XREF_DS5849_BUF_SETMIXBINS, discriminated by callee.
SOOVPA<13> CDirectSoundBuffer_SetMixBins_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETMIXBINS, 1,
    {
        { 0x32, XREF_DS5849_VOICE_SETMIXBINS },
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

// ?SetMixBins@CDirectSoundStream@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 82 bytes; call@0x36 -> voice SetMixBins).
SOOVPA<13> CDirectSoundStream_SetMixBins_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_SETMIXBINS },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x16, 0x68 },
        { 0x1C, 0x15 },
        { 0x24, 0x00 },
        { 0x2C, 0x57 },
        { 0x33, 0x04 },
        { 0x3A, 0x85 },
        { 0x40, 0x68 },
        { 0x4B, 0x8B },
        { 0x51, 0x00 }
    }
};

// _IDirectSoundBuffer_SetMixBins@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> XREF_DS5849_BUF_SETMIXBINS)
SOOVPA<13> IDirectSoundBuffer8_SetMixBins_1_0_5849 =
{
    0, 13, XREF_DS5849_INTERFACE_SETMIXBINS, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETMIXBINS },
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

// IDirectSoundBuffer::SetMixBinVolumes and IDirectSoundStream::SetMixBinVolumes,
// the other twin: its voice thunk is the one whose tail call lands on
// CMcpxVoiceClient::SetVolume.

// ?SetVolume@CMcpxVoiceClient@DirectSound@@QAEJXZ (dsound.lib 5849, 152 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<12> CMcpxVoiceClient_SetVolume_1_0_5849 =
{
    0, 12, XREF_DS5849_MCPX_SETVOLUME, 0,
    {
        { 0x00, 0x55 },
        { 0x0D, 0x8D },
        { 0x1B, 0x8D },
        { 0x29, 0x64 },
        { 0x36, 0xEA },
        { 0x44, 0x0C },
        { 0x52, 0xC7 },
        { 0x60, 0x82 },
        { 0x6D, 0x54 },
        { 0x7B, 0xFE },
        { 0x89, 0x72 },
        { 0x97, 0xC3 }
    }
};

// ?SetMixBinVolumes@CDirectSoundVoice@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 29 bytes; call@0x15 -> MCPX voice client SetVolume).
// XRef chain level: saved to XREF_DS5849_VOICE_SETMIXBINVOLUMES, discriminated by callee.
SOOVPA<13> CDirectSoundVoice_SetMixBinVolumes_1_0_5849 =
{
    0, 13, XREF_DS5849_VOICE_SETMIXBINVOLUMES, 1,
    {
        { 0x15, XREF_DS5849_MCPX_SETVOLUME },
        { 0x00, 0x56 },
        { 0x01, 0x8B },
        { 0x02, 0x74 },
        { 0x03, 0x24 },
        { 0x05, 0xFF },
        { 0x07, 0x24 },
        { 0x0A, 0x4E },
        { 0x0C, 0xE8 },
        { 0x11, 0x8B },
        { 0x14, 0xE8 },
        { 0x19, 0x5E },
        { 0x1C, 0x00 }
    }
};

// ?SetMixBinVolumes@CDirectSoundBuffer@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> voice SetMixBinVolumes).
// XRef chain level: saved to XREF_DS5849_BUF_SETMIXBINVOLUMES, discriminated by callee.
SOOVPA<13> CDirectSoundBuffer_SetMixBinVolumes_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETMIXBINVOLUMES, 1,
    {
        { 0x32, XREF_DS5849_VOICE_SETMIXBINVOLUMES },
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

// ?SetMixBinVolumes@CDirectSoundStream@DirectSound@@QAGJPBU_DSMIXBINS@@@Z
// (dsound.lib 5849, 82 bytes; call@0x36 -> voice SetMixBinVolumes).
SOOVPA<13> CDirectSoundStream_SetMixBinVolumes_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_SETMIXBINVOLUMES },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x16, 0x68 },
        { 0x1C, 0x15 },
        { 0x24, 0x00 },
        { 0x2C, 0x57 },
        { 0x33, 0x04 },
        { 0x3A, 0x85 },
        { 0x40, 0x68 },
        { 0x4B, 0x8B },
        { 0x51, 0x00 }
    }
};

// _IDirectSoundBuffer_SetMixBinVolumes@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> XREF_DS5849_BUF_SETMIXBINVOLUMES)
SOOVPA<13> IDirectSoundBuffer8_SetMixBinVolumes_1_0_5849 =
{
    0, 13, XREF_DS5849_INTERFACE_SETMIXBINVOLUMES, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETMIXBINVOLUMES },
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

// ?GetStatus@CMcpxBuffer@DirectSound@@QAEJPAK@Z (dsound.lib, 66 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundBuffer_GetStatusT_1_0_5849 =
{
    0, 8, XREF_DS5849_BUF_GETSTATUS_T, 0,
    {
        { 0x00, 0x0F },
        { 0x09, 0x80 },
        { 0x12, 0x66 },
        { 0x1B, 0xC2 },
        { 0x25, 0x09 },
        { 0x2E, 0x23 },
        { 0x37, 0xD8 },
        { 0x41, 0x00 }
    }
};

// ?GetStatus@CDirectSoundBuffer@DirectSound@@QAGJPAK@Z (dsound.lib, 81 bytes; call@0x35 ?GetStatus@CMcpxBuffer@DirectSound@@QAEJPAK@Z -> XREF_DS5849_BUF_GETSTATUS_T)
// XRef chain level: saved to XREF_DS5849_BUF_GETSTATUS, discriminated by callee.
SOOVPA<9> CDirectSoundBuffer_GetStatus_1_0_5849 =
{
    0, 9, XREF_DS5849_BUF_GETSTATUS, 1,
    {
        { 0x35, XREF_DS5849_BUF_GETSTATUS_T },
        { 0x00, 0x56 },
        { 0x0C, 0x00 },
        { 0x16, 0x68 },
        { 0x22, 0x05 },
        { 0x2D, 0x48 },
        { 0x39, 0x85 },
        { 0x44, 0xFF },
        { 0x50, 0x00 }
    }
};

// _IDirectSoundBuffer_GetStatus@8 (dsound.lib, 28 bytes; call@0x15 -> XREF_DS5849_BUF_GETSTATUS)
SOOVPA<9> IDirectSoundBuffer8_GetStatus_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_GETSTATUS },
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x07, 0x08 },
        { 0x0B, 0xC0 },
        { 0x0F, 0x1B },
        { 0x13, 0x51 },
        { 0x19, 0xC2 },
        { 0x1B, 0x00 }
    }
};

// ?DoWork@CDirectSound@DirectSound@@QAGXXZ (dsound.lib, 49 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSound_DoWork_1_0_5849 =
{
    0, 8, XREF_DS5849_DOWORK, 0,
    {
        { 0x00, 0x56 },
        { 0x06, 0x83 },
        { 0x0D, 0x0F },
        { 0x14, 0x24 },
        { 0x19, 0xE8 },
        { 0x22, 0x68 },
        { 0x28, 0x15 },
        { 0x30, 0x00 }
    }
};

// _DirectSoundDoWork@0 (dsound.lib, 41 bytes; call@0x14 -> XREF_DS5849_DOWORK)
SOOVPA<9> DirectSoundDoWork_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x14, XREF_DS5849_DOWORK },
        { 0x00, 0x56 },
        { 0x06, 0x0F },
        { 0x09, 0xA1 },
        { 0x11, 0x06 },
        { 0x18, 0x85 },
        { 0x1C, 0x0B },
        { 0x22, 0xFF },
        { 0x28, 0xC3 }
    }
};

// ?Pause@CMcpxStream@DirectSound@@QAEJK@Z (dsound.lib, 142 bytes)
SOOVPA<13> CMcpxStream_Pause_1_0_5849 =
{
    0, 13, XREF_DS5849_STR_PAUSE_T, 0,
    {
        { 0x00, 0x8B },
        { 0x0B, 0x57 },
        { 0x17, 0x66 },
        { 0x23, 0x0F },
        { 0x31, 0x5F },
        { 0x3A, 0xB7 },
        { 0x46, 0xF8 },
        { 0x52, 0xC8 },
        { 0x5E, 0x24 },
        { 0x69, 0xE0 },
        { 0x75, 0x66 },
        { 0x81, 0x33 },
        { 0x8D, 0x00 }
    }
};

// ?Pause@CDirectSoundStream@DirectSound@@QAGJK@Z (dsound.lib, 81 bytes;
// call@0x34 -> XREF_DS5849_STR_PAUSE_T)
SOOVPA<14> CDirectSoundStream_Pause_1_0_5849 =
{
    0, 14, -1, 1,
    {
        { 0x35, XREF_DS5849_STR_PAUSE_T },
        { 0x00, 0x56 },
        { 0x06, 0x83 },
        { 0x0D, 0x0F },
        { 0x14, 0x74 },
        { 0x1B, 0xFF },
        { 0x21, 0xB8 },
        { 0x28, 0x8B },
        { 0x2E, 0x24 },
        { 0x34, 0xE8 },
        { 0x3C, 0xF8 },
        { 0x44, 0xFF },
        { 0x4A, 0x8B },
        { 0x50, 0x00 }
    }
};

// ?FlushEx@CDirectSoundStream@DirectSound@@QAGJ_JK@Z (dsound.lib, 106 bytes)
// XRef-save signature (chain leaf, byte-unique).
SOOVPA<8> CDirectSoundStream_FlushExI_1_0_5849 =
{
    0, 8, XREF_DS5849_STR_FLUSHEX, 0,
    {
        { 0x00, 0x55 },
        { 0x0F, 0x00 },
        { 0x1E, 0xFF },
        { 0x2D, 0x14 },
        { 0x3C, 0x75 },
        { 0x4B, 0x00 },
        { 0x5C, 0xFF },
        { 0x69, 0x00 }
    }
};

// _IDirectSoundStream_FlushEx@16 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_STR_FLUSHEX)
SOOVPA<9> IDirectSoundStream_FlushEx_1_0_5849 =
{
    0, 9, -1, 1,
    {
        { 0x11, XREF_DS5849_STR_FLUSHEX },
        { 0x00, 0xFF },
        { 0x03, 0x10 },
        { 0x06, 0x24 },
        { 0x09, 0x74 },
        { 0x0D, 0x74 },
        { 0x10, 0xE8 },
        { 0x15, 0xC2 },
        { 0x17, 0x00 }
    }
};

// _XAudioDownloadEffectsImage@16 (dsound.lib, 514 bytes)
SOOVPA<8> XAudioDownloadEffectsImage_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x24, 0x0A },
        { 0x48, 0xFF },
        { 0x6D, 0xF3 },
        { 0x90, 0xE8 },
        { 0xB6, 0xFC },
        { 0xDA, 0x00 },
        { 0xFF, 0x85 }
    }
};
// _DirectSoundUseFullHRTF@0 (dsound.lib, 31 bytes)
SOOVPA<8> DirectSoundUseFullHRTF_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x56 },
        { 0x06, 0x0F },
        { 0x08, 0xF0 },
        { 0x0E, 0x85 },
        { 0x11, 0x74 },
        { 0x13, 0x68 },
        { 0x19, 0x15 },
        { 0x1E, 0xC3 }
    }
};
// _IDirectSound_Release@4 (dsound.lib 5849, 22 bytes). The Xbox interface
// thunk adjusts the object by -8 and dispatches Release through the native
// vtable; unpatched it runs against the raw host IDirectSound8 Cxbx hands out
// and faults. XMV video decode releases a DirectSound every frame. This -8
// this-offset is unique to IDirectSound (buffers use -0x1C), so the byte
// pattern locates it unambiguously.
SOOVPA<8> IDirectSound_Release_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x8B },
        { 0x04, 0x8D },
        { 0x06, 0xF8 },
        { 0x07, 0xF7 },
        { 0x0B, 0x23 },
        { 0x10, 0xFF },
        { 0x12, 0x08 },
        { 0x13, 0xC2 }
    }
};

// _IDirectSound_SynchPlayback@4 (dsound.lib 5849, 24 bytes). Waits for the APU
// voice queue to reach a sync point; unpatched it calls a native helper that
// walks the Xbox object internals and faults on the host object. XMV calls it
// every frame for A/V pacing -- a no-op is correct for the host mixer.
SOOVPA<8> IDirectSound_SynchPlayback_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x8B },
        { 0x04, 0x8B },
        { 0x05, 0xC8 },
        { 0x06, 0x83 },
        { 0x08, 0xF8 },
        { 0x09, 0xF7 },
        { 0x0F, 0x51 },
        { 0x10, 0xE8 }
    }
};

// ?SetOutputBuffer@CDirectSoundVoice@DirectSound@@QAGJPAUIDirectSoundBuffer@@@Z
// (dsound.lib 5849, 84 bytes). This leaf accesses native voice state, so XACT
// callers must be redirected through the public HLE buffer method below.
SOOVPA<13> CDirectSoundVoice_SetOutputBuffer_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETOUTPUTBUFFER_T, 0,
    {
        { 0x00, 0x53 },
        { 0x06, 0x8D },
        { 0x0D, 0x57 },
        { 0x14, 0x8B },
        { 0x1B, 0x00 },
        { 0x22, 0x29 },
        { 0x29, 0x0C },
        { 0x30, 0xD8 },
        { 0x37, 0x10 },
        { 0x3E, 0x85 },
        { 0x45, 0xE8 },
        { 0x4C, 0x5F },
        { 0x53, 0x00 }
    }
};

// ?SetOutputBuffer@CDirectSoundBuffer@DirectSound@@QAGJPAUIDirectSoundBuffer@@@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> voice SetOutputBuffer).
SOOVPA<13> CDirectSoundBuffer_SetOutputBuffer_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETOUTPUTBUFFER, 1,
    {
        { 0x32, XREF_DS5849_BUF_SETOUTPUTBUFFER_T },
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

// _IDirectSoundBuffer_SetOutputBuffer@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> CDirectSoundBuffer::SetOutputBuffer).
SOOVPA<13> IDirectSoundBuffer_SetOutputBuffer_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETOUTPUTBUFFER },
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

// ?Use3DVoiceData@CDirectSoundBuffer@DirectSound@@QAGJH@Z
// (dsound.lib 5849, 76 bytes).
SOOVPA<16> CDirectSoundBuffer_Use3DVoiceData_1_0_5849 =
{
    0, 16, XREF_DS5849_BUF_USE3DVOICEDATA, 0,
    {
        { 0x00, 0xE8 },
        { 0x05, 0x83 },
        { 0x0B, 0x00 },
        { 0x0F, 0x74 },
        { 0x14, 0x0B },
        { 0x1A, 0xFF },
        { 0x20, 0xB8 },
        { 0x23, 0x00 },
        { 0x28, 0xFF },
        { 0x2D, 0x74 },
        { 0x30, 0xE8 },
        { 0x37, 0x8B },
        { 0x3B, 0x68 },
        { 0x41, 0x15 },
        { 0x46, 0x8B },
        { 0x4B, 0x00 }
    }
};

// ?Use3DVoiceData@CDirectSoundStream@DirectSound@@QAGJH@Z
// (dsound.lib 5849, 80 bytes).
SOOVPA<16> CDirectSoundStream_Use3DVoiceData_1_0_5849 =
{
    0, 16, -1, 0,
    {
        { 0x00, 0xE8 },
        { 0x05, 0x83 },
        { 0x0B, 0x00 },
        { 0x0F, 0x74 },
        { 0x15, 0x68 },
        { 0x1A, 0xFF },
        { 0x20, 0xB8 },
        { 0x24, 0x80 },
        { 0x2A, 0x04 },
        { 0x2F, 0x0C },
        { 0x34, 0xE8 },
        { 0x39, 0x85 },
        { 0x3F, 0x68 },
        { 0x44, 0xFF },
        { 0x4A, 0x8B },
        { 0x4F, 0x00 }
    }
};

// _IDirectSoundBuffer_Use3DVoiceData@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> CDirectSoundBuffer::Use3DVoiceData).
SOOVPA<13> IDirectSoundBuffer_Use3DVoiceData_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_USE3DVOICEDATA },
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

// ?SetPitch@CDirectSoundVoice@DirectSound@@QAGJJ@Z
// (dsound.lib 5849, 25 bytes).
SOOVPA<16> CDirectSoundVoice_SetPitch_1_0_5849 =
{
    0, 16, XREF_DS5849_VOICE_SETPITCH, 0,
    {
        { 0x00, 0x8B },
        { 0x01, 0x44 },
        { 0x02, 0x24 },
        { 0x03, 0x04 },
        { 0x04, 0x8B },
        { 0x05, 0x48 },
        { 0x06, 0x10 },
        { 0x08, 0x54 },
        { 0x09, 0x24 },
        { 0x0B, 0x89 },
        { 0x0C, 0x51 },
        { 0x0E, 0x8B },
        { 0x10, 0x0C },
        { 0x11, 0xE8 },
        { 0x16, 0xC2 },
        { 0x18, 0x00 }
    }
};

// ?SetPitch@CDirectSoundStream@DirectSound@@QAGJJ@Z
// (dsound.lib 5849, 78 bytes; call@0x36 -> voice SetPitch).
SOOVPA<17> CDirectSoundStream_SetPitch_1_0_5849 =
{
    0, 17, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_SETPITCH },
        { 0x00, 0x56 },
        { 0x01, 0xE8 },
        { 0x0F, 0xF0 },
        { 0x10, 0x74 },
        { 0x11, 0x16 },
        { 0x12, 0x85 },
        { 0x13, 0xF6 },
        { 0x14, 0x74 },
        { 0x15, 0x0B },
        { 0x16, 0x68 },
        { 0x29, 0x44 },
        { 0x2E, 0x74 },
        { 0x33, 0x04 },
        { 0x35, 0xE8 },
        { 0x3D, 0xF8 },
        { 0x40, 0x68 }
    }
};

// ?SetPitch@CDirectSoundBuffer@DirectSound@@QAGJJ@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> voice SetPitch).
// XRef chain level: saved to XREF_DS5849_BUF_SETPITCH, discriminated by callee.
SOOVPA<13> CDirectSoundBuffer_SetPitch_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETPITCH, 1,
    {
        { 0x32, XREF_DS5849_VOICE_SETPITCH },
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

// _IDirectSoundBuffer_SetPitch@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> XREF_DS5849_BUF_SETPITCH)
SOOVPA<13> IDirectSoundBuffer8_SetPitch_1_0_5849 =
{
    0, 13, XREF_DS5849_INTERFACE_SETPITCH, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETPITCH },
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

// ?GetVoiceProperties@CMcpxVoiceClient@DirectSound@@QAEJPAU_DSVOICEPROPS@@@Z
// (dsound.lib 5849, 399 bytes).
SOOVPA<15> CMcpxVoiceClient_GetVoiceProperties_1_0_5849 =
{
    0, 15, XREF_DS5849_MCPX_GETVOICEPROPS, 0,
    {
        { 0x00, 0x55 },
        { 0x12, 0xFC },
        { 0x26, 0x53 },
        { 0x36, 0x30 },
        { 0x48, 0xD0 },
        { 0x5B, 0x89 },
        { 0x6D, 0x8B },
        { 0x7F, 0xC1 },
        { 0x91, 0xC1 },
        { 0xA3, 0x89 },
        { 0xB6, 0xEE },
        { 0xC8, 0x89 },
        { 0xDA, 0x16 },
        { 0xEC, 0xFB },
        { 0xFF, 0x4F }
    }
};

// ?GetVoiceProperties@CDirectSoundVoice@DirectSound@@QAGJPAU_DSVOICEPROPS@@@Z
// (dsound.lib 5849, 19 bytes; call@0x0C -> MCPX voice client).
SOOVPA<16> CDirectSoundVoice_GetVoiceProperties_1_0_5849 =
{
    0, 16, XREF_DS5849_VOICE_GETVOICEPROPS, 1,
    {
        { 0x0C, XREF_DS5849_MCPX_GETVOICEPROPS },
        { 0x00, 0x8B },
        { 0x01, 0x44 },
        { 0x02, 0x24 },
        { 0x03, 0x04 },
        { 0x04, 0xFF },
        { 0x05, 0x74 },
        { 0x06, 0x24 },
        { 0x07, 0x08 },
        { 0x08, 0x8B },
        { 0x09, 0x48 },
        { 0x0A, 0x0C },
        { 0x0B, 0xE8 },
        { 0x10, 0xC2 },
        { 0x11, 0x08 },
        { 0x12, 0x00 }
    }
};

// ?GetVoiceProperties@CDirectSoundStream@DirectSound@@QAGJPAU_DSVOICEPROPS@@@Z
// (dsound.lib 5849, 82 bytes; call@0x36 -> DirectSound voice).
SOOVPA<17> CDirectSoundStream_GetVoiceProperties_1_0_5849 =
{
    0, 17, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_GETVOICEPROPS },
        { 0x00, 0x56 },
        { 0x01, 0xE8 },
        { 0x0F, 0xF0 },
        { 0x10, 0x74 },
        { 0x11, 0x16 },
        { 0x12, 0x85 },
        { 0x13, 0xF6 },
        { 0x14, 0x74 },
        { 0x15, 0x0B },
        { 0x16, 0x68 },
        { 0x29, 0x44 },
        { 0x2E, 0x74 },
        { 0x33, 0x04 },
        { 0x35, 0xE8 },
        { 0x3D, 0xF8 },
        { 0x40, 0x68 }
    }
};

// ?GetVoiceProperties@CDirectSoundBuffer@DirectSound@@QAGJPAU_DSVOICEPROPS@@@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> DirectSound voice).
// XRef chain level: saved to XREF_DS5849_BUF_GETVOICEPROPS, discriminated by callee.
SOOVPA<13> CDirectSoundBuffer_GetVoiceProperties_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_GETVOICEPROPS, 1,
    {
        { 0x32, XREF_DS5849_VOICE_GETVOICEPROPS },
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

// _IDirectSoundBuffer_GetVoiceProperties@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> XREF_DS5849_BUF_GETVOICEPROPS)
SOOVPA<13> IDirectSoundBuffer8_GetVoiceProperties_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_GETVOICEPROPS },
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

// ?SetFormat@CDirectSoundVoice@DirectSound@@QAGJPBUtWAVEFORMATEX@@@Z
// (dsound.lib 5849, 68 bytes).
SOOVPA<13> CDirectSoundVoice_SetFormat_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETFORMAT_T, 0,
    {
        { 0x00, 0x56 },
        { 0x05, 0x8B },
        { 0x0B, 0x74 },
        { 0x0E, 0xE8 },
        { 0x16, 0x09 },
        { 0x1B, 0xE8 },
        { 0x21, 0x4E },
        { 0x27, 0x14 },
        { 0x2C, 0x8B },
        { 0x34, 0x85 },
        { 0x37, 0x08 },
        { 0x3B, 0xE8 },
        { 0x43, 0x00 }
    }
};

// ?SetFormat@CDirectSoundBuffer@DirectSound@@QAGJPBUtWAVEFORMATEX@@@Z
// (dsound.lib 5849, 78 bytes; call@0x32 -> voice SetFormat).
SOOVPA<13> CDirectSoundBuffer_SetFormat_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETFORMAT, 1,
    {
        { 0x32, XREF_DS5849_BUF_SETFORMAT_T },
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

// ?SetFormat@CDirectSoundStream@DirectSound@@QAGJPBUtWAVEFORMATEX@@@Z
// (dsound.lib 5849, 78 bytes; call@0x36 -> voice SetFormat).
SOOVPA<17> CDirectSoundStream_SetFormat_1_0_5849 =
{
    0, 17, -1, 1,
    {
        { 0x36, XREF_DS5849_BUF_SETFORMAT_T },
        { 0x00, 0x56 },
        { 0x01, 0xE8 },
        { 0x0F, 0xF0 },
        { 0x10, 0x74 },
        { 0x11, 0x16 },
        { 0x12, 0x85 },
        { 0x13, 0xF6 },
        { 0x14, 0x74 },
        { 0x15, 0x0B },
        { 0x16, 0x68 },
        { 0x29, 0x44 },
        { 0x2E, 0x74 },
        { 0x33, 0x04 },
        { 0x35, 0xE8 },
        { 0x3D, 0xF8 },
        { 0x40, 0x68 }
    }
};

// _IDirectSoundBuffer_SetFormat@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> CDirectSoundBuffer::SetFormat).
SOOVPA<13> IDirectSoundBuffer_SetFormat_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETFORMAT },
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

// ?StopEx@CDirectSoundBuffer@DirectSound@@QAGJ_JK@Z
// (dsound.lib 5849, 89 bytes).
SOOVPA<13> CDirectSoundBuffer_StopEx_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_STOPEX, 0,
    {
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x16, 0x68 },
        { 0x1C, 0x15 },
        { 0x24, 0x00 },
        { 0x2C, 0x8B },
        { 0x33, 0x18 },
        { 0x3A, 0x24 },
        { 0x42, 0xF6 },
        { 0x47, 0x68 },
        { 0x52, 0x8B },
        { 0x58, 0x00 }
    }
};

// _IDirectSoundBuffer_StopEx@16 (dsound.lib 5849, 36 bytes;
// call@0x1D -> CDirectSoundBuffer::StopEx).
SOOVPA<13> IDirectSoundBuffer_StopEx_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x1D, XREF_DS5849_BUF_STOPEX },
        { 0x00, 0xFF },
        { 0x03, 0x10 },
        { 0x06, 0x24 },
        { 0x09, 0x74 },
        { 0x0C, 0x8B },
        { 0x0F, 0x74 },
        { 0x13, 0xC0 },
        { 0x16, 0xD9 },
        { 0x19, 0x23 },
        { 0x1C, 0xE8 },
        { 0x21, 0xC2 },
        { 0x23, 0x00 }
    }
};

// The standalone 3D calculator dsound.lib exports to titles that do their own
// 3D audio, and the Set3DVoiceData entry points that apply its results. The
// calculator is hooked at its bodies: IDirectSound3DCalculator_Calculate3D
// and _GetVoiceData are jumps to them (and a linker may chain the jump).
SOOVPA<12> CDirectSound3DCalculator_Calculate3D_1_0_5849 =
{
    0, 12, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x17, 0x78 },
        { 0x2E, 0x04 },
        { 0x45, 0x2C },
        { 0x5C, 0xD2 },
        { 0x73, 0x78 },
        { 0x8B, 0x03 },
        { 0xA2, 0x00 },
        { 0xB9, 0x54 },
        { 0xD1, 0x8D },
        { 0xE7, 0x75 },
        { 0xFF, 0x54 }
    }
};

SOOVPA<12> CDirectSound3DCalculator_GetVoiceData_1_0_5849 =
{
    0, 12, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x17, 0x75 },
        { 0x2E, 0x10 },
        { 0x45, 0x46 },
        { 0x5C, 0xEC },
        { 0x72, 0xE8 },
        { 0x8B, 0x04 },
        { 0xA2, 0xD9 },
        { 0xB9, 0xC0 },
        { 0xD0, 0x60 },
        { 0xE7, 0x01 },
        { 0xFF, 0x43 }
    }
};

// The Set3DVoiceData wrappers are byte-identical to their siblings, so the
// chain starts at the byte-unique CDirectSoundVoice thunk and climbs by call
// target: thunk -> buffer wrapper -> C entry, and thunk -> stream wrapper.
SOOVPA<12> CDirectSoundVoice_Set3DVoiceData_1_0_5849 =
{
    0, 12, XREF_DS5849_VOICE_SET3DVOICEDATA, 0,
    {
        { 0x00, 0x8B },
        { 0x17, 0x01 },
        { 0x2E, 0x8B },
        { 0x45, 0x00 },
        { 0x5C, 0x8B },
        { 0x73, 0x08 },
        { 0x8B, 0x00 },
        { 0xA2, 0x8B },
        { 0xB9, 0x20 },
        { 0xD0, 0x8B },
        { 0xE7, 0x00 },
        { 0xFF, 0x89 }
    }
};

SOOVPA<13> CDirectSoundBuffer_Set3DVoiceData_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SET3DVOICEDATA, 1,
    {
        { 0x32, XREF_DS5849_VOICE_SET3DVOICEDATA },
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
// Also the XRef anchor of IDirectSoundBuffer8_Set3DVoiceData: a C entry is a
// 28-byte body shared with every sibling, so only its call target names it.

// IDirectSoundBuffer::Set3DVoiceData (28 bytes; call@0x15 -> XREF_DS5849_BUF_SET3DVOICEDATA)
SOOVPA<13> IDirectSoundBuffer8_Set3DVoiceData_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SET3DVOICEDATA },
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

SOOVPA<13> CDirectSoundStream_Set3DVoiceData_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_SET3DVOICEDATA },
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x16, 0x68 },
        { 0x1C, 0x15 },
        { 0x24, 0x00 },
        { 0x2C, 0x57 },
        { 0x33, 0x04 },
        { 0x3A, 0x85 },
        { 0x40, 0x68 },
        { 0x4B, 0x8B },
        { 0x51, 0x00 }
    }
};

// Both notification signatures also match retail 5849. The 5659 table
// defines them later in hle_database.cpp's include order.
extern SOOVPA<13> CDirectSoundBuffer_SetNotificationPositions_1_0_5659;
extern SOOVPA<14> IDirectSoundBuffer_SetNotificationPositions_1_0_5659;

// ?SetHeadroom@CDirectSoundVoice@DirectSound@@QAGJK@Z (dsound.lib, 35 bytes)
SOOVPA<12> CDirectSoundVoice_SetHeadroom_1_0_5849 =
{
    0, 12, XREF_DS5849_VOICE_SETHEADROOM, 0,
    {
        { 0x00, 0x8B },
        { 0x03, 0x04 },
        { 0x06, 0x10 },
        { 0x09, 0x20 },
        { 0x0C, 0x74 },
        { 0x0F, 0x2B },
        { 0x12, 0x48 },
        { 0x15, 0x70 },
        { 0x18, 0x4A },
        { 0x1A, 0xE8 },
        { 0x1F, 0x5E },
        { 0x22, 0x00 }
    }
};

// SetHeadroom shares both wrapper bodies with SetPitch except for the callee.
SOOVPA<13> CDirectSoundBuffer_SetHeadroom_1_0_5849 =
{
    0, 13, XREF_DS5849_BUF_SETHEADROOM, 1,
    {
        { 0x32, XREF_DS5849_VOICE_SETHEADROOM },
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

// _IDirectSoundBuffer_SetHeadroom@8 (dsound.lib 5849, 28 bytes;
// call@0x15 -> XREF_DS5849_BUF_SETHEADROOM)
SOOVPA<13> IDirectSoundBuffer8_SetHeadroom_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x15, XREF_DS5849_BUF_SETHEADROOM },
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

// The 5558 frequency chain is identical in 5849 and defined later in the database.
extern SOOVPA<12> CDirectSoundVoice_SetFrequency_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_SetFrequency_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_SetFrequency_1_0_5558;

// The stream wrappers share a body. Resolve the individual voice callees.
SOOVPA<13> CDirectSoundStream_SetEG_1_0_5849 =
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

SOOVPA<13> CDirectSoundStream_SetFilter_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5558_VOICE_SETFILTER },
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

// CDirectSoundStream::SetHeadroom shares SetPitch's wrapper shape. The
// voice callee distinguishes it from the other two-argument setters.
SOOVPA<13> CDirectSoundStream_SetHeadroom_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x36, XREF_DS5849_VOICE_SETHEADROOM },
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

// SynchPlayback and CommitEffectData have identical public wrappers in
// 5849. Resolve both by their callees, regardless of link order.
SOOVPA<12> CMcpxAPU_SynchPlayback_1_0_5849 =
{
    0, 12, XREF_DS5849_APU_SYNCHPLAYBACK, 0,
    {
        { 0x00, 0x55 },
        { 0x17, 0xF0 },
        { 0x2E, 0xF8 },
        { 0x45, 0x88 },
        { 0x5C, 0x01 },
        { 0x73, 0x00 },
        { 0x8B, 0x80 },
        { 0xA2, 0xFC },
        { 0xB9, 0x83 },
        { 0xD0, 0x82 },
        { 0xE7, 0xC7 },
        { 0xFF, 0x00 }
    }
};

// XRef chain level: saved to XREF_DS5849_SYNCHPLAYBACK, discriminated by callee.
SOOVPA<13> CDirectSound_SynchPlayback_1_0_5849 =
{
    0, 13, XREF_DS5849_SYNCHPLAYBACK, 1,
    {
        { 0x31, XREF_DS5849_APU_SYNCHPLAYBACK },
        { 0x00, 0x56 },
        { 0x06, 0x83 },
        { 0x0D, 0x0F },
        { 0x14, 0x74 },
        { 0x1B, 0xFF },
        { 0x22, 0x05 },
        { 0x29, 0x44 },
        { 0x30, 0xE8 },
        { 0x37, 0x8B },
        { 0x40, 0xFF },
        { 0x46, 0x8B },
        { 0x4C, 0x00 }
    }
};

// _IDirectSound_SynchPlayback@4 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_SYNCHPLAYBACK)
SOOVPA<13> IDirectSound_SynchPlaybackXRef_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x11, XREF_DS5849_SYNCHPLAYBACK },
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

// XRef-save signature (chain leaf, byte-unique).
SOOVPA<12> CDirectSound_CommitEffectData_1_0_5849 =
{
    0, 12, XREF_DS5849_COMMITEFFECTDATA, 0,
    {
        { 0x00, 0x56 },
        { 0x07, 0x3D },
        { 0x0E, 0xB6 },
        { 0x15, 0x0B },
        { 0x1C, 0x15 },
        { 0x23, 0x40 },
        { 0x2B, 0x08 },
        { 0x32, 0x6A },
        { 0x3B, 0x85 },
        { 0x3F, 0x68 },
        { 0x45, 0x15 },
        { 0x4F, 0x00 }
    }
};

// _IDirectSound_CommitEffectData@4 (dsound.lib, 24 bytes; call@0x11 -> XREF_DS5849_COMMITEFFECTDATA)
SOOVPA<13> IDirectSound_CommitEffectData_1_0_5849 =
{
    0, 13, -1, 1,
    {
        { 0x11, XREF_DS5849_COMMITEFFECTDATA },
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

// _IDirectSound_SetEffectData@24
SOOVPA<8> IDirectSound_SetEffectData_1_0_5849 =
{
    0, 8, -1, 0,
    {
        { 0x00, 0x55 },
        { 0x05, 0x1C },
        { 0x0B, 0x18 },
        { 0x11, 0x83 },
        { 0x17, 0xF7 },
        { 0x1D, 0xC9 },
        { 0x21, 0xE8 },
        { 0x29, 0x00 }
    }
};

// The listener wrapper still has the 3936 interface adjustment and ret 12.
// Identify it by its call to the 5849 CDirectSound implementation.
SOOVPA<12> CDirectSound_SetAllParameters_1_0_5849 =
{
    0, 12, XREF_DSSETALLPARAMETERSA, 0,
    {
        { 0x00, 0x56 },
        { 0x14, 0x74 },
        { 0x29, 0x00 },
        { 0x3E, 0x79 },
        { 0x52, 0x8B },
        { 0x67, 0x89 },
        { 0x7C, 0x8B },
        { 0x91, 0x8B },
        { 0xA5, 0x08 },
        { 0xBA, 0x70 },
        { 0xD0, 0x85 },
        { 0xE4, 0x00 }
    }
};

// The vector setters share the same ABI and deferred stereo handling.
// Require the buffer interface adjustment (-0x1C) to exclude the listener.
SOOVPA<12> IDirectSoundBuffer_Deferred3dVector_1_0_5849 =
{
    0, 12, -1, 0,
    {
        { 0x00, 0x55 }, { 0x07, 0x45 }, { 0x0E, 0x0C }, { 0x16, 0x45 },
        { 0x18, 0x83 }, { 0x19, 0xC0 }, { 0x1A, 0xE4 }, { 0x1D, 0xD9 },
        { 0x25, 0xC9 }, { 0x2C, 0xE8 }, { 0x32, 0xC2 }, { 0x33, 0x14 }
    }
};

// The 5849 voice settings moved the position and distance fields and
// changed the dirty bits. The two outer calls still match the 5233 chain.
SOOVPA<14> CDirectSoundVoice_SetPosition_1_0_5849 =
{
    0, 14, XREF_DS5233_VOICE_SETPOSITION, 0,
    {
        { 0x00, 0x55 }, { 0x08, 0x10 }, { 0x0B, 0xB4 }, { 0x12, 0x89 },
        { 0x14, 0x08 }, { 0x23, 0x0C }, { 0x32, 0x10 }, { 0x3C, 0x80 },
        { 0x3E, 0x02 }, { 0x3F, 0x01 }, { 0x40, 0xF6 }, { 0x47, 0xE8 },
        { 0x4F, 0xC2 }, { 0x50, 0x14 }
    }
};

SOOVPA<14> CDirectSoundVoice_SetMinDistance_1_0_5849 =
{
    0, 14, XREF_DS5233_VOICE_SETMINDISTANCE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x38 }, { 0x1D, 0x80 },
        { 0x1F, 0x02 }, { 0x20, 0x20 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

SOOVPA<14> CDirectSoundVoice_SetMaxDistance_1_0_5849 =
{
    0, 14, XREF_DS5233_VOICE_SETMAXDISTANCE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x0D, 0x8B },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x3C }, { 0x1D, 0x80 },
        { 0x1F, 0x02 }, { 0x20, 0x20 }, { 0x24, 0x0C }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

// The buffer Pause chain is shared with 5558, included later in the database.
extern SOOVPA<12> CMcpxBuffer_Pause_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_Pause_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_Pause_1_0_5558;

// Retail 5659 and 5849 share the voice implementation. The outer
// buffer calls still follow the 5233 chain, including the interface thunk.
SOOVPA<12> CDirectSoundVoice_SetI3DL2Source_1_0_5849 =
{
    0, 12, XREF_DS5233_VOICE_SETI3DL2SOURCE, 0,
    {
        { 0x00, 0x8B }, { 0x12, 0x8B }, { 0x24, 0x00 }, { 0x36, 0x00 },
        { 0x49, 0x00 }, { 0x5B, 0x00 }, { 0x6D, 0x00 }, { 0x7F, 0x00 },
        { 0x92, 0x89 }, { 0xA4, 0x89 }, { 0xB6, 0x7F }, { 0xC9, 0x00 }
    }
};

extern SOOVPA<11> CDirectSoundBuffer_SetI3DL2Source_1_0_5233;
extern SOOVPA<11> IDirectSoundBuffer_SetI3DL2Source_1_0_5233;

// Distinguish SetMode from other scalar setters by both the mode field
// and the dirty bit it sets before committing deferred changes.
SOOVPA<14> CDirectSoundVoice_SetMode_1_0_5849 =
{
    0, 14, XREF_DS5233_VOICE_SETMODE, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x10 }, { 0x09, 0xB4 }, { 0x10, 0x08 },
        { 0x11, 0x89 }, { 0x12, 0x50 }, { 0x13, 0x40 }, { 0x1D, 0x80 },
        { 0x1E, 0x48 }, { 0x1F, 0x02 }, { 0x20, 0x40 }, { 0x29, 0xE8 },
        { 0x30, 0xC2 }, { 0x31, 0x0C }
    }
};

extern SOOVPA<11> CDirectSoundBuffer_SetMode_1_0_5233;
extern SOOVPA<11> IDirectSoundBuffer_SetMode_1_0_5233;

// The 5558 envelope and filter call chains are unchanged in 5849.
extern SOOVPA<12> CMcpxVoiceClient_SetEG_1_0_5558;
extern SOOVPA<13> CDirectSoundVoice_SetEG_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_SetEG_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_SetEG_1_0_5558;
extern SOOVPA<12> CMcpxVoiceClient_SetFilter_1_0_5558;
extern SOOVPA<13> CDirectSoundVoice_SetFilter_1_0_5558;
extern SOOVPA<13> CDirectSoundBuffer_SetFilter_1_0_5558;
extern SOOVPA<13> IDirectSoundBuffer_SetFilter_1_0_5558;

OOVPATable DSound_1_0_5849[] =
{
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
        (OOVPA*)&CDirectSoundStream_SetEG_1_0_5849, XTL::EmuIDirectSoundStream_SetEG,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetEG"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundStream_SetFilter_1_0_5849, XTL::EmuIDirectSoundStream_SetFilter,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetFilter"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetMode_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetMode (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetMode_1_0_5233, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetMode (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetMode_1_0_5233, XTL::EmuCDirectSoundBuffer_SetDeferred3dParam,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMode"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetI3DL2Source_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetI3DL2Source (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetI3DL2Source_1_0_5233, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetI3DL2Source (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetI3DL2Source_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetI3DL2Source,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetI3DL2Source"
        #endif
    },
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
    // IDirectSoundBuffer::Release
    {
        (OOVPA*)&IDirectSoundBuffer_Release_1_0_4627,
        XTL::EmuIDirectSoundBuffer8_Release,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Release"
        #endif
    },
    {
        (OOVPA*)&CMcpxAPU_SynchPlayback_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxAPU::SynchPlayback (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SynchPlayback_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SynchPlayback (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSound_SynchPlaybackXRef_1_0_5849,
        XTL::EmuIDirectSound8_SynchPlayback,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SynchPlayback"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_CommitEffectData_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CommitEffectData (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSound_CommitEffectData_1_0_5849,
        XTL::EmuIDirectSound8_CommitEffectData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_CommitEffectData"
        #endif
    },
    // CDirectSoundVoice::SetOutputBuffer (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetOutputBuffer_1_0_5849,
        XTL::EmuIDirectSoundStream_SetOutputBuffer,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetOutputBuffer (XREF)"
        #endif
    },
    // CDirectSoundBuffer::SetOutputBuffer (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetOutputBuffer_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetOutputBuffer (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetOutputBuffer
    {
        (OOVPA*)&IDirectSoundBuffer_SetOutputBuffer_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetOutputBuffer,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetOutputBuffer"
        #endif
    },
    // CDirectSoundBuffer::Use3DVoiceData
    {
        (OOVPA*)&CDirectSoundBuffer_Use3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Use3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Use3DVoiceData"
        #endif
    },
    // IDirectSoundBuffer::Use3DVoiceData
    {
        (OOVPA*)&IDirectSoundBuffer_Use3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_Use3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_Use3DVoiceData"
        #endif
    },
    // CDirectSoundStream::Use3DVoiceData
    {
        (OOVPA*)&CDirectSoundStream_Use3DVoiceData_1_0_5849,
        XTL::EmuIDirectSoundStream_Use3DVoiceData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_Use3DVoiceData"
        #endif
    },
    // CDirectSoundVoice::SetPitch (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetPitch_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetPitch (XREF)"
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
        "CMcpxVoiceClient::GetVoiceProperties (XREF)"
        #endif
    },
    // CDirectSoundVoice::GetVoiceProperties (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_GetVoiceProperties_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::GetVoiceProperties (XREF)"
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
    // CDirectSoundVoice::SetFormat (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetFormat_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetFormat (XREF)"
        #endif
    },
    // CDirectSoundBuffer::SetFormat
    {
        (OOVPA*)&CDirectSoundBuffer_SetFormat_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetFormat,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetFormat"
        #endif
    },
    // CDirectSoundStream::SetFormat
    {
        (OOVPA*)&CDirectSoundStream_SetFormat_1_0_5849,
        XTL::EmuIDirectSoundStream_SetFormat,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetFormat"
        #endif
    },
    // IDirectSoundBuffer::SetFormat
    {
        (OOVPA*)&IDirectSoundBuffer_SetFormat_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetFormat,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetFormat"
        #endif
    },
    // CDirectSoundBuffer::StopEx (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_StopEx_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::StopEx (XREF)"
        #endif
    },
    // IDirectSoundBuffer::StopEx
    {
        (OOVPA*)&IDirectSoundBuffer_StopEx_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_StopEx,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_StopEx"
        #endif
    },
    // CDirectSound::CreateSoundBuffer (XREF save)
    {
        (OOVPA*)&CDirectSound_CreateSoundBuffer_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::CreateSoundBuffer (XREF)"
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
    // IDirectSound8::CreateSoundStream
    {
        (OOVPA*)&IDirectSound8_CreateSoundStream_1_0_5849,
        XTL::EmuIDirectSound8_CreateSoundStream,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_CreateSoundStream"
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
    // CMcpxBuffer::Play (5849 LTCG image-derived; thiscall shim)
    {
        (OOVPA*)&CMcpxBuffer_Play_LTCG_1_0_5849,
        XTL::EmuMcpxBuffer_Play,
        #ifdef _DEBUG_TRACE
        "EmuMcpxBuffer_Play"
        #endif
    },
    // CMcpxBuffer::Play state-gated (5849 LTCG image-derived; thiscall shim)
    {
        (OOVPA*)&CMcpxBuffer_PlayStateGated_LTCG_1_0_5849,
        XTL::EmuMcpxBuffer_PlayStateGated,
        #ifdef _DEBUG_TRACE
        "EmuMcpxBuffer_PlayStateGated"
        #endif
    },
    // CMcpxBuffer::Stop (5849 LTCG image-derived; thiscall shim)
    {
        (OOVPA*)&CMcpxBuffer_Stop_LTCG_1_0_5849,
        XTL::EmuMcpxBuffer_Stop,
        #ifdef _DEBUG_TRACE
        "EmuMcpxBuffer_Stop"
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
    // CDirectSoundBuffer::SetVolume
    {
        (OOVPA*)&CDirectSoundBuffer_SetVolume_1_0_5849,
        XTL::EmuIDirectSoundBuffer8_SetVolume,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetVolume"
        #endif
    },
    // CDirectSoundStream::SetVolume
    {
        (OOVPA*)&CDirectSoundStream_SetVolume_1_0_5849,
        XTL::EmuCDirectSoundStream_SetVolume,
        #ifdef _DEBUG_TRACE
        "EmuCDirectSoundStream_SetVolume"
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
    // CMcpxVoiceClient::SetMixBins (XREF save)
    {
        (OOVPA*)&CMcpxVoiceClient_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxVoiceClient::SetMixBins (XREF)"
        #endif
    },
    // CDirectSoundVoice::SetMixBins (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetMixBins_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetMixBins (XREF)"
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
        "CMcpxVoiceClient::SetVolume (XREF)"
        #endif
    },
    // CDirectSoundVoice::SetMixBinVolumes (XREF save)
    {
        (OOVPA*)&CDirectSoundVoice_SetMixBinVolumes_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice::SetMixBinVolumes (XREF)"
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
    // CMcpxStream::Pause (XREF save)
    {
        (OOVPA*)&CMcpxStream_Pause_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CMcpxStream::Pause (XREF)"
        #endif
    },
    // CDirectSoundStream::Pause
    {
        (OOVPA*)&CDirectSoundStream_Pause_1_0_5849,
        XTL::EmuCDirectSoundStream_Pause,
        #ifdef _DEBUG_TRACE
        "EmuCDirectSoundStream_Pause"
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
    // CDirectSoundBuffer::SetNotificationPositions (XREF save)
    {
        (OOVPA*)&CDirectSoundBuffer_SetNotificationPositions_1_0_5659, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetNotificationPositions (XREF)"
        #endif
    },
    // IDirectSoundBuffer::SetNotificationPositions
    {
        (OOVPA*)&IDirectSoundBuffer_SetNotificationPositions_1_0_5659,
        XTL::EmuIDirectSoundBuffer8_SetNotificationPositions,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetNotificationPositions"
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
    {
        (OOVPA*)&IDirectSound_SetEffectData_1_0_5849,
        XTL::EmuIDirectSound8_SetEffectData,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetEffectData"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundStream_SetHeadroom_1_0_5849,
        XTL::EmuIDirectSoundStream_SetHeadroom,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundStream_SetHeadroom"
        #endif
    },
    {
        (OOVPA*)&CDirectSound_SetAllParameters_1_0_5849,
        0,
        #ifdef _DEBUG_TRACE
        "CDirectSound::SetAllParameters (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSound8_SetAllParameters_1_0_3936,
        XTL::EmuIDirectSound8_SetAllParameters,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSound8_SetAllParameters"
        #endif
    },
    {
        (OOVPA*)&CSetConeAngles_1_0_4627, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer::SetConeAngles (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetConeAngles_1_0_4627,
        XTL::EmuIDirectSoundBuffer8_SetConeAngles,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetConeAngles"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetPosition_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice_SetPosition (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetPosition_1_0_5233, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer_SetPosition (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetPosition_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetPosition,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetPosition"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetMinDistance_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice_SetMinDistance (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetMinDistance_1_0_5233, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer_SetMinDistance (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetMinDistance_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetMinDistance,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMinDistance"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundVoice_SetMaxDistance_1_0_5849, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundVoice_SetMaxDistance (XREF)"
        #endif
    },
    {
        (OOVPA*)&CDirectSoundBuffer_SetMaxDistance_1_0_5233, 0,
        #ifdef _DEBUG_TRACE
        "CDirectSoundBuffer_SetMaxDistance (XREF)"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_SetMaxDistance_1_0_5233, XTL::EmuIDirectSoundBuffer8_SetMaxDistance,
        #ifdef _DEBUG_TRACE
        "EmuIDirectSoundBuffer8_SetMaxDistance"
        #endif
    },
    {
        (OOVPA*)&IDirectSoundBuffer_Deferred3dFloat_1_0_4627,
        XTL::EmuCDirectSoundBuffer_SetDeferred3dParam,
        #ifdef _DEBUG_TRACE
        "EmuCDirectSoundBuffer_SetDeferred3dParam",
        #endif
        OOVPA_FLAG_PATCH_ALL
    },
    {
        (OOVPA*)&IDirectSoundBuffer_Deferred3dVector_1_0_5849,
        XTL::EmuCDirectSoundBuffer_SetDeferred3dVector,
        #ifdef _DEBUG_TRACE
        "EmuCDirectSoundBuffer_SetDeferred3dVector",
        #endif
        OOVPA_FLAG_PATCH_ALL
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
};

uint32 DSound_1_0_5849_SIZE = sizeof(DSound_1_0_5849);
