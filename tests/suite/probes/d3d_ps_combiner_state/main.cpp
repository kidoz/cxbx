// d3d_ps_combiner_state -- verifies that D3DRS_PS* SetRenderState calls
// re-program the combiner of an already bound pixel shader handle (the
// NFS Underground 2 pixel-shader programming pattern).
#include "xdk_xtrace.h"

static const D3DCOLOR COL_CLEAR = 0xFF000010;
static const D3DCOLOR COL_TEX = 0xFF28A0F0; // R=0x28, G=0xA0, B=0xF0

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};

#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

static D3DTexture* create_solid_texture(D3DCOLOR color)
{
    D3DTexture* texture = D3DDevice_CreateTexture2(4, 4, 1, 1, 0,
                                                   D3DFMT_LIN_A8R8G8B8,
                                                   D3DRTYPE_TEXTURE);
    if(texture == NULL)
    {
        return NULL;
    }
    D3DLOCKED_RECT lock;
    lock.pBits = NULL;
    D3DTexture_LockRect(texture, 0, &lock, NULL, 0);
    if(lock.pBits == NULL)
    {
        return NULL;
    }
    for(int y = 0; y < 4; ++y)
    {
        DWORD* row = (DWORD*)((BYTE*)lock.pBits + y * lock.Pitch);
        for(int x = 0; x < 4; ++x)
        {
            row[x] = color;
        }
    }
    D3DTexture_UnlockRect(texture, 0);
    return texture;
}

static void draw_quad(float x0, float y0, D3DCOLOR color)
{
    const VERTEX tris[6] = {
        { x0, y0, 0.0f, 1.0f, color, 0.5f, 0.5f },
        { x0 + 128.0f, y0, 0.0f, 1.0f, color, 0.5f, 0.5f },
        { x0, y0 + 128.0f, 0.0f, 1.0f, color, 0.5f, 0.5f },
        { x0 + 128.0f, y0, 0.0f, 1.0f, color, 0.5f, 0.5f },
        { x0 + 128.0f, y0 + 128.0f, 0.0f, 1.0f, color, 0.5f, 0.5f },
        { x0, y0 + 128.0f, 0.0f, 1.0f, color, 0.5f, 0.5f },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, tris, sizeof(VERTEX));
}

static void program_passthrough_t0()
{
    D3DDevice_SetRenderState(D3DRS_PSALPHAINPUTS0, PS_COMBINERINPUTS(
        PS_REGISTER_T0 | PS_CHANNEL_ALPHA, PS_REGISTER_ONE | PS_CHANNEL_ALPHA,
        PS_REGISTER_ZERO, PS_REGISTER_ZERO));
    D3DDevice_SetRenderState(D3DRS_PSRGBINPUTS0, PS_COMBINERINPUTS(
        PS_REGISTER_T0, PS_REGISTER_ONE, PS_REGISTER_ZERO, PS_REGISTER_ZERO));
    D3DDevice_SetRenderState(D3DRS_PSRGBOUTPUTS0, PS_COMBINEROUTPUTS(
        PS_REGISTER_DISCARD, PS_REGISTER_DISCARD, PS_REGISTER_R0, 0));
    D3DDevice_SetRenderState(D3DRS_PSALPHAOUTPUTS0, PS_COMBINEROUTPUTS(
        PS_REGISTER_DISCARD, PS_REGISTER_DISCARD, PS_REGISTER_R0, 0));
    D3DDevice_SetRenderState(D3DRS_PSFINALCOMBINERINPUTSABCD, PS_COMBINERINPUTS(
        PS_REGISTER_ZERO, PS_REGISTER_ZERO, PS_REGISTER_R0, PS_REGISTER_ZERO));
    D3DDevice_SetRenderState(D3DRS_PSFINALCOMBINERINPUTSEFG, PS_COMBINERINPUTS(
        PS_REGISTER_ZERO, PS_REGISTER_ZERO, PS_REGISTER_R0 | PS_CHANNEL_ALPHA,
        PS_REGISTER_ZERO));
}

void __cdecl main()
{
    xt_begin("d3d_ps_combiner_state");

    xt_chk("ps.create_hle", 1,
           xt_is_hle_patched((const void*)D3DDevice_CreatePixelShader));
    xt_chk("ps.set_hle", 1,
           xt_is_hle_patched((const void*)D3DDevice_SetPixelShader));
    xt_chk("ps.simple_hle", 1,
           xt_is_hle_patched((const void*)D3DDevice_SetRenderState_Simple));
    xt_chk("ps.texmodes_hle", 1,
           xt_is_hle_patched((const void*)D3DDevice_SetRenderState_PSTextureModes));
    if(!xt_is_hle_patched((const void*)D3DDevice_CreatePixelShader) ||
       !xt_is_hle_patched((const void*)D3DDevice_SetPixelShader) ||
       !xt_is_hle_patched((const void*)D3DDevice_SetRenderState_Simple) ||
       !xt_is_hle_patched((const void*)D3DDevice_SetRenderState_PSTextureModes))
    {
        xt_end_and_exit();
    }

    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    xt_chk("d3d.object_ok", 1, d3d != NULL);

    D3DPRESENT_PARAMETERS present;
    ZeroMemory(&present, sizeof(present));
    present.BackBufferWidth = 640;
    present.BackBufferHeight = 480;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.BackBufferCount = 1;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;

    D3DDevice* device = NULL;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                   D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                   &present, &device);
    xt_chk("d3d.device_ok", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || device == NULL)
    {
        xt_end_and_exit();
    }

    D3DTexture* texture = create_solid_texture(COL_TEX);
    xt_chk("ps.texture_ok", 1, texture != NULL);
    if(texture == NULL)
    {
        xt_end_and_exit();
    }

    // Minimal handle enabling PSH mode; its own combiner discards stage 0 and
    // leaves R0.rgb unwritten, as in NFSU2's 0x98E50 helper.
    D3DPIXELSHADERDEF psd;
    ZeroMemory(&psd, sizeof(psd));
    psd.PSCombinerCount = PS_COMBINERCOUNT(1, 0);
    psd.PSTextureModes = PS_TEXTUREMODES(PS_TEXTUREMODES_PROJECT2D,
                                         PS_TEXTUREMODES_NONE,
                                         PS_TEXTUREMODES_NONE,
                                         PS_TEXTUREMODES_NONE);
    psd.PSFinalCombinerInputsABCD = 0x130F0300;
    psd.PSFinalCombinerInputsEFG = 0x0C201C00;

    DWORD handle = 0;
    D3DDevice_CreatePixelShader(&psd, &handle);
    xt_chk("ps.handle_ok", 1, handle != 0);

    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState(D3DRS_ZENABLE, FALSE);
    D3DDevice_SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetTexture(0, texture);

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetPixelShader(handle);
    draw_quad(448.0f, 64.0f, 0xFFFFFFFF);

    // Program the bound handle through D3DRS_PS* simple render states.
    program_passthrough_t0();
    draw_quad(64.0f, 64.0f, 0xFFFFFFFF);

    // Re-program only stage-0 RGB input to T0*V0; remaining words persist.
    D3DDevice_SetRenderState(D3DRS_PSRGBINPUTS0, PS_COMBINERINPUTS(
        PS_REGISTER_T0, PS_REGISTER_V0, PS_REGISTER_ZERO, PS_REGISTER_ZERO));
    draw_quad(256.0f, 64.0f, 0xFF00FF00);

    D3DDevice_SetPixelShader(0);
    D3DSurface* backBuffer = D3DDevice_GetBackBuffer2(0);
    xt_chk("d3d.backbuffer_ok", 1, backBuffer != NULL);
    if(backBuffer != NULL)
    {
        D3DLOCKED_RECT lock;
        lock.pBits = NULL;
        D3DSurface_LockRect(backBuffer, &lock, NULL, D3DLOCK_READONLY);
        xt_chk("d3d.lock_ok", 1, lock.pBits != NULL);
        if(lock.pBits != NULL)
        {
            xt_chk("ps.dummy_alone_not_tex", 1,
                   read_pixel(lock.pBits, lock.Pitch, 512, 128) !=
                       (COL_TEX & 0x00FFFFFF));
            xt_chk_u32("ps.simple_passthrough_tex", COL_TEX & 0x00FFFFFF,
                       read_pixel(lock.pBits, lock.Pitch, 128, 128));
            xt_chk_u32("ps.simple_update_modulate", 0x00A000,
                       read_pixel(lock.pBits, lock.Pitch, 320, 128));
            xt_chk_u32("ps.clear_control", COL_CLEAR & 0x00FFFFFF,
                       read_pixel(lock.pBits, lock.Pitch, 320, 360));
        }
    }

    xt_end_and_exit();
}
