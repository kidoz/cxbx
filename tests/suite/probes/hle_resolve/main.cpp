// hle_resolve -- asserts the emulator's OOVPA/HLE pass actually resolved and
// patched the XDK library functions this image links.
//
// Built with the real XDK 5849 toolchain and linking the real d3d8.lib /
// dsound.lib, this image contains byte-identical library code to what real
// 5849 titles ship. At boot the emulator's HLE pass scans the image against
// its OOVPA signature database (D3D8.1.0.5849.inl et al.) and overwrites each
// located function's prologue with `jmp <host wrapper>` (0xE9 rel32 into the
// emulator's own module, far above guest address space -- see
// EmuInstallWrapper in emulation_runtime.cpp). The probe reads its own function
// prologues and checks, per function, that the patch landed.
//
// Expectations encode current reality: `1` = signature must resolve (a FAIL
// is a signature/HLE regression), `0` = documented gap (a FAIL here means the
// coverage IMPROVED -- update the expectation and the golden). DSOUND has no
// 5849 OOVPA table at all, so every DSOUND entry currently expects 0.
#include <xtl.h>
#include <dsound.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

extern "C" ULONG __cdecl DbgPrint(const char* Format, ...);
extern "C" VOID __stdcall HalReturnToFirmware(ULONG Routine);

// Undocumented dsound.lib exports (no XDK header declares them): the standalone
// 3D calculator and the Set3DVoiceData entry points that apply its results.
extern "C" {
void WINAPI IDirectSound3DCalculator_Calculate3D(void* pListener, void* pBuffer);
void WINAPI IDirectSound3DCalculator_GetVoiceData(const void* pListener, const void* pBuffer,
                                                  const void* pI3DL2Listener,
                                                  const void* pI3DL2Buffer, void* pVoiceData);
HRESULT WINAPI IDirectSoundBuffer_Set3DVoiceData(LPDIRECTSOUNDBUFFER pBuffer,
                                                 const void* pVoiceData);
HRESULT WINAPI IDirectSoundStream_Set3DVoiceData(LPDIRECTSOUNDSTREAM pStream,
                                                 const void* pVoiceData);
}

// --------------------------------------------------------------------------
// trace harness (same protocol as every probe; see tests/suite/README.md)
// --------------------------------------------------------------------------
static HANDLE g_trace = INVALID_HANDLE_VALUE;
static int g_checks = 0;
static int g_fails = 0;

static void emit(const char* line)
{
    if(g_trace != INVALID_HANDLE_VALUE)
    {
        DWORD cb;
        WriteFile(g_trace, line, (DWORD)strlen(line), &cb, NULL);
        WriteFile(g_trace, "\n", 1, &cb, NULL);
    }
    DbgPrint("XT| %s\n", line);
}

static void emitf(const char* fmt, ...)
{
    char line[480];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1, fmt, ap);
    line[sizeof(line) - 1] = 0;
    va_end(ap);
    emit(line);
}

static void chk(const char* name, int expect, int got)
{
    g_checks++;
    if(expect != got)
        g_fails++;
    emitf("CHK  %s expect=%d got=%d %s", name, expect, got,
          (expect == got) ? "PASS" : "FAIL");
}

// --------------------------------------------------------------------------
// HLE-patch detection
// --------------------------------------------------------------------------
// Anything at/above this is host emulator space; the guest image + RAM window
// live far below it.
#define GUEST_TOP 0x04000000UL

static DWORD jump_target(const unsigned char* p)
{
    return (DWORD)(p + 5) + *(const DWORD*)(p + 1);
}

static int is_hle_patched(const void* fn)
{
    const unsigned char* p = (const unsigned char*)fn;
    // A frame thunk some entries use: push ebp; mov ebp, esp; pop ebp; jmp.
    if(p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && p[3] == 0x5D && p[4] == 0xE9)
        p += 4;
    if(p[0] != 0xE9)
        return 0;
    DWORD tgt = jump_target(p);
    if(tgt >= GUEST_TOP)
        return 1;
    // Follow one guest-local jump (linker thunk) and re-test.
    p = (const unsigned char*)tgt;
    return p[0] == 0xE9 && jump_target(p) >= GUEST_TOP;
}

// --------------------------------------------------------------------------
// function tables
// --------------------------------------------------------------------------
typedef struct
{
    const char* name;
    const void* fn;
    int expect; // 1 = must be HLE-patched, 0 = documented gap
} XFUNC;

#define XF(f, e) { #f, (const void*)(f), (e) }

// Every entry below has an OOVPA registered in D3D8.1.0.5849.inl. An
// expect=0 entry is SIGNATURE DEBT: its table entry's signature does not
// byte-match the 5849 library code, so it never resolves on real 5849 titles
// either. Fixing one (tools/oovpa/gen_oovpa.py) flips its check to FAIL --
// update the expectation to 1 and refresh the golden. 2026-07-08: the original
// nine-entry debt list was regenerated down to one; SetRenderStateNotInline
// stays 0 deliberately (the "SetRenderState_Simple" OOVPA matches an internal
// __fastcall(Method, Value) helper, not the stdcall D3DRS-enum entry point,
// so a fresh signature for it must wait for a matching Emu impl).
static const XFUNC k_d3d[] = {
    // core render path + the hand-authored 5849/5933 signatures
    XF(Direct3D_CreateDevice, 1),
    XF(D3DDevice_Clear, 1),
    XF(D3DDevice_Swap, 1),
    XF(D3DDevice_SetRenderTarget, 1),
    XF(D3DDevice_MakeSpace, 1),
    XF(D3DDevice_Begin, 1),
    XF(D3DDevice_SetVertexData2f, 1),
    XF(D3DDevice_SetVertexData4f, 1),
    XF(D3DDevice_SetVertexDataColor, 1),
    XF(D3DDevice_End, 1),
    // generated 5849 signature set
    XF(Direct3D_GetAdapterDisplayMode, 1),
    XF(D3DDevice_GetBackBuffer2, 1),
    XF(D3DDevice_SetViewport, 1),
    XF(D3DDevice_SetShaderConstantMode, 1),
    XF(D3DDevice_GetRenderTarget2, 1),
    XF(D3DDevice_GetDepthStencilSurface2, 1),
    XF(D3DDevice_GetTile, 1),
    XF(D3DDevice_CreateVertexShader, 1),
    XF(D3DDevice_CreatePixelShader, 1),
    XF(D3DDevice_SetPixelShader, 1),
    XF(D3DDevice_CreateTexture2, 1),
    XF(D3DDevice_SetIndices, 1),
    XF(D3DDevice_SetTexture, 1),
    XF(D3DDevice_GetDisplayMode, 1),
    XF(D3DDevice_EnableOverlay, 1),
    XF(D3DDevice_CreateVertexBuffer2, 1),
    XF(D3DDevice_UpdateOverlay, 1),
    XF(D3DDevice_GetOverlayUpdateStatus, 1),
    XF(D3DDevice_BlockUntilVerticalBlank, 1),
    XF(D3DDevice_SetVerticalBlankCallback, 1),
    XF(D3DDevice_SetTextureState_TexCoordIndex, 1),
    XF(D3DDevice_SetRenderState_CullMode, 1),
    XF(D3DDevice_SetRenderState_NormalizeNormals, 1),
    XF(D3DDevice_SetRenderState_TextureFactor, 1),
    XF(D3DDevice_SetRenderState_ZBias, 1),
    XF(D3DDevice_SetRenderState_EdgeAntiAlias, 1),
    XF(D3DDevice_SetRenderState_FillMode, 1),
    XF(D3DDevice_SetRenderState_FogColor, 1),
    XF(D3DDevice_SetRenderState_Dxt1NoiseEnable, 1),
    XF(D3DDevice_SetRenderStateNotInline, 0),
    XF(D3DDevice_SetRenderState_ZEnable, 1),
    XF(D3DDevice_SetRenderState_StencilEnable, 1),
    XF(D3DDevice_SetRenderState_MultiSampleAntiAlias, 1),
    XF(D3DDevice_SetRenderState_ShadowFunc, 1),
    XF(D3DDevice_SetRenderState_YuvEnable, 1),
    XF(D3DDevice_SetTransform, 1),
    XF(D3DDevice_GetTransform, 1),
    XF(D3DDevice_SetStreamSource, 1),
    XF(D3DDevice_SetVertexShader, 1),
    XF(D3DDevice_DrawVertices, 1),
    XF(D3DDevice_DrawVerticesUP, 1),
    XF(D3DDevice_SetLight, 1),
    XF(D3DDevice_DrawIndexedVertices, 1),
    XF(D3DDevice_SetMaterial, 1),
    XF(D3DDevice_LightEnable, 1),
    XF(D3DVertexBuffer_Lock2, 1),
    XF(D3DResource_Register, 1),
    XF(D3DResource_Release, 1),
    XF(D3DResource_IsBusy, 1),
    XF(D3DSurface_GetDesc, 1),
    XF(D3DSurface_LockRect, 1),
    XF(D3DBaseTexture_GetLevelCount, 1),
    XF(D3DTexture_GetSurfaceLevel2, 1),
    XF(D3DTexture_LockRect, 1),
};

// DSOUND: the DSOUND 5849 table (DSound.1.0.5849.inl) hooks the distinct-code
// functions directly and the byte-identical thin wrappers via XRef signatures
// (the wrapper's rel32 call target is matched against the located internal
// CDirectSound_* method -- generated with gen_oovpa.py --xref-func).
// DirectSoundDoWork stays 0: no Emu impl exists for it.
static const XFUNC k_dsound[] = {
    XF(DirectSoundCreate, 1),
    XF(DirectSoundCreateBuffer, 1),
    XF(DirectSoundCreateStream, 1),
    XF(IDirectSound_CreateSoundBuffer, 1),
    XF(IDirectSound_SetI3DL2Listener, 1),
    XF(IDirectSound_SetMixBinHeadroom, 1),
    XF(IDirectSound_SetOrientation, 1),
    XF(IDirectSound_SetDistanceFactor, 1),
    XF(IDirectSound_SetRolloffFactor, 1),
    XF(IDirectSound_SetDopplerFactor, 1),
    XF(IDirectSound_SetPosition, 1),
    XF(IDirectSound_SetVelocity, 1),
    XF(IDirectSound_DownloadEffectsImage, 1),
    XF(IDirectSound_CommitDeferredSettings, 1),
    // Buffer methods (hooked via chained XRef signatures).
    XF(IDirectSoundBuffer_SetBufferData, 1),
    XF(IDirectSoundBuffer_Play, 1),
    XF(IDirectSoundBuffer_Stop, 1),
    XF(IDirectSoundBuffer_SetPlayRegion, 1),
    XF(IDirectSoundBuffer_SetLoopRegion, 1),
    XF(IDirectSoundBuffer_SetVolume, 1),
    XF(IDirectSoundBuffer_SetCurrentPosition, 1),
    XF(IDirectSoundBuffer_GetCurrentPosition, 1),
    // Position notifications stay 0: no 5849 table entry exists for them
    // (DSound.1.0.5849.inl; only the 5659 table has the pair, and the 5849
    // library's bodies match those signatures at every registered offset).
    // Until one is registered the XDK's own code runs on the HLE buffer and
    // faults in it.
    XF(IDirectSoundBuffer_SetNotificationPositions, 0),
    // Mix-bin volumes, voice properties and pitch (SetMixBins is listed with
    // the ring-buffer surface below). CDirectSoundVoice::SetMixBins and
    // CDirectSoundVoice::SetMixBinVolumes are byte-identical, so those two
    // chains start at a byte-unique CMcpxVoiceClient method.
    XF(IDirectSoundBuffer_SetMixBinVolumes, 1),
    XF(IDirectSoundBuffer_GetVoiceProperties, 1),
    XF(IDirectSoundBuffer_SetPitch, 1),
    // Ring-buffer surface (the NestopiaX soundNES.cpp pattern). Unlock stays
    // 0: ~20 bytes of mostly relocations with a byte-identical twin in real
    // title images and no call to discriminate by -- unhookable; the guest
    // implementation is call-free (a validated no-op), tolerated un-HLE'd.
    XF(IDirectSoundBuffer_Lock, 1),
    XF(IDirectSoundBuffer_Unlock, 0),
    XF(IDirectSoundBuffer_SetMixBins, 1),
    XF(IDirectSoundBuffer_GetStatus, 1),
    // Per-frame pump + the stream wrappers NestopiaX's music path drives.
    // SetEG stays 0: it is not registered. Its CDirectSoundVoice thunk is one
    // of three byte-identical 19-byte thunks (with SetFilter and SetLFO), so
    // hooking it takes a callee-anchored chain like the mix-bin setters --
    // documented debt; the un-HLE'd wrapper runs guest code against the fake
    // X_CDirectSoundStream object.
    XF(DirectSoundDoWork, 1),
    XF(XAudioDownloadEffectsImage, 1),
    XF(DirectSoundUseFullHRTF, 1),
    XF(IDirectSoundStream_Pause, 1),
    XF(IDirectSoundStream_FlushEx, 1),
    XF(IDirectSoundStream_SetEG, 0),
    XF(IDirectSoundStream_SetMixBins, 1),
    XF(IDirectSoundStream_SetMixBinVolumes, 1),
    XF(IDirectSoundStream_GetVoiceProperties, 1),
    XF(IDirectSoundStream_SetPitch, 1),
    XF(IDirectSoundStream_SetVolume, 1),
    // The standalone 3D calculator (undocumented exports) and the entry points
    // that apply its results. Un-hooked, that library code calls through a
    // table only the XDK's own DirectSoundCreate initialises.
    XF(IDirectSound3DCalculator_Calculate3D, 1),
    XF(IDirectSound3DCalculator_GetVoiceData, 1),
    XF(IDirectSoundBuffer_Set3DVoiceData, 1),
    XF(IDirectSoundStream_Set3DVoiceData, 1),
};

// XAPI input family (Xapi.1.0.5849.inl). These are the functions a title's
// menu/controller loop lives on; hooking them + CXBX_INPUT_STATE injection
// enables headless input. XInitDevices stays 0: its 8-byte wrapper is almost
// entirely relocations, so no verifiable signature exists (the un-HLE'd
// guest init is harmless one-time OHCI register reads).
static const XFUNC k_xapi[] = {
    XF(XInitDevices, 0),
    XF(XGetDevices, 1),
    XF(XGetDeviceChanges, 1),
    XF(XInputOpen, 1),
    XF(XInputClose, 1),
    XF(XInputGetCapabilities, 1),
    XF(XInputGetState, 1),
    XF(XInputSetState, 1),
};

static int run_table(const char* prefix, const XFUNC* t, int n)
{
    int resolved = 0;
    char name[128];
    for(int i = 0; i < n; i++)
    {
        int got = is_hle_patched(t[i].fn);
        resolved += got;
        _snprintf(name, sizeof(name) - 1, "%s.%s.hle", prefix, t[i].name);
        name[sizeof(name) - 1] = 0;
        chk(name, t[i].expect, got);
    }
    emitf("EV   %s.resolved n=%d/%d", prefix, resolved, n);
    return resolved;
}

void __cdecl main()
{
    g_trace = CreateFile("D:\\hle_resolve.trace", GENERIC_WRITE, 0, NULL,
                         CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    emit("#suite xbox-conformance v1");
    emit("#probe hle_resolve");
    emit("EV   boot toolchain=xdk5849 libs=d3d8+dsound");

    run_table("d3d", k_d3d, sizeof(k_d3d) / sizeof(k_d3d[0]));
    run_table("dsound", k_dsound, sizeof(k_dsound) / sizeof(k_dsound[0]));
    run_table("xapi", k_xapi, sizeof(k_xapi) / sizeof(k_xapi[0]));

    emitf("#result hle_resolve verdict=%s checks=%d fail=%d",
          g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    emit("#end");

    if(g_trace != INVALID_HANDLE_VALUE)
        CloseHandle(g_trace);

    HalReturnToFirmware(2);
}
