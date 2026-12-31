// Entry points exercised by retail startup, built by check_sdk_versions.py.
// Never enter a native SDK body with an emulator-owned device.
#include "xdk_xtrace.h"

#define HOOK(fn) xt_chk(#fn, 1, xt_is_hle_patched((const void*)fn))

void __cdecl main()
{
    xt_begin("startup_hooks");
#if SDK_BUILD == 5344
    HOOK(D3DDevice_SetRenderState_VertexBlend);
    HOOK(D3DDevice_SetRenderState_BackFillMode);
    HOOK(D3DDevice_SetRenderState_TwoSidedLighting);
    HOOK(D3DDevice_SetRenderState_StencilFail);
    HOOK(D3DDevice_SetRenderState_MultiSampleMode);
    HOOK(D3DDevice_SetRenderState_MultiSampleRenderTargetMode);
    HOOK(D3DDevice_SetRenderState_MultiSampleMask);
    HOOK(D3DDevice_SetRenderState_SampleAlpha);
    HOOK(D3DDevice_SetRenderState_LogicOp);
    HOOK(D3DDevice_SetRenderState_FrontFace);
    HOOK(D3DDevice_SetRenderState_LineWidth);
    HOOK(D3DDevice_SetRenderState_PSTextureModes);
    HOOK(D3DDevice_SetRenderState_OcclusionCullEnable);
    HOOK(D3DDevice_SetRenderState_StencilCullEnable);
    HOOK(D3DDevice_SetRenderState_RopZRead);
    HOOK(D3DDevice_SetRenderState_RopZCmpAlwaysRead);
    HOOK(D3DDevice_SetRenderState_DoNotCullUncompressed);
    HOOK(D3DDevice_SetTextureState_BorderColor);
    HOOK(D3DDevice_SetTextureState_BumpEnv);
    HOOK(D3DDevice_SetTextureState_ColorKeyColor);
    HOOK(D3DDevice_InsertFence);
    HOOK(D3DDevice_BlockOnFence);
    HOOK(D3DDevice_IsFencePending);
    HOOK(IDirectSound_SetDistanceFactor);
    HOOK(IDirectSound_SetDopplerFactor);
    HOOK(IDirectSound_SetRolloffFactor);
    HOOK(IDirectSound_SetPosition);
    HOOK(IDirectSound_SetVelocity);
    HOOK(IDirectSound_CommitDeferredSettings);
    HOOK(IDirectSoundBuffer_Release);
#elif SDK_BUILD == 5788
    HOOK(IDirectSoundStream_Pause);
    HOOK(IDirectSoundBuffer_SetPosition);
    HOOK(IDirectSoundBuffer_SetMinDistance);
    HOOK(IDirectSoundBuffer_SetMaxDistance);
    HOOK(D3DDevice_SetPixelShaderConstant);
    HOOK(D3DDevice_SetTextureState_TexCoordIndex);
    HOOK(D3DDevice_SetRenderState_CullMode);

    // Both getters are inline reads of the guest arrays seeded at HLE startup.
    DWORD value = 0;
    D3DDevice_GetTextureStageState(0, D3DTSS_COLOROP, &value);
    xt_chk("stage0_color", D3DTOP_MODULATE, value);
    D3DDevice_GetTextureStageState(1, D3DTSS_COLOROP, &value);
    xt_chk("stage1_color", D3DTOP_DISABLE, value);
    D3DDevice_GetRenderState(D3DRS_FOGEND, &value);
    xt_chk("fog_end", 0x3F800000, value);
#else
#error Unknown startup ABI
#endif
    xt_end_and_exit();
}
