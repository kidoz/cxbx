// d3d_blend_constant -- pixel-exact verification that the Xbox constant
// blend factors blend with the D3DRS_BLENDCOLOR value. The conversion table
// mapped D3DBLEND_CONSTANTCOLOR and D3DBLEND_CONSTANTALPHA to ONE and their
// inverted forms to ZERO (a warning per set), and never forwarded
// D3DRS_BLENDCOLOR (its simple-state encode was unmapped). Arx Fatalis
// cross-fades its intro with CONSTANTALPHA over INVCONSTANTALPHA and blend
// colour 0xC0C0C0C0; those draws were replaced by "source, unchanged".
//
// All rectangles draw opaque white over a blue clear with alpha blending on:
//   60..160 x 60..140    0x00204060  CONSTANTCOLOR, ZERO, colour 0xFF204060
//   220..320 x 60..140   0x00DFBF9F  INVCONSTANTCOLOR, ZERO, same colour
//   380..480 x 60..140   0x008080FF  CONSTANTALPHA, INVCONSTANTALPHA,
//                                    colour 0x80000000 (a = 128/255)
//   60..160 x 220..300   0x004040FF  CONSTANTALPHA, INVCONSTANTALPHA,
//                                    colour 0x40000000 (a = 64/255)
//   220..320 x 220..300  0x007F7F7F  INVCONSTANTALPHA, ZERO, a = 128/255
//   380..480 x 220..300  0x001030FF  CONSTANTCOLOR, INVCONSTANTCOLOR,
//                                    colour 0xFF103030
//   540..620 x 220..300  0x00FFFFFF  ONE, ZERO with that colour still set
//   60..240 x 340..420   0x00000090  two overlapping shadows, one blend
//   everything else      stays blue (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

// A rectangle covering the pixels X0..X1-1 x Y0..Y1-1, as a triangle list.
#define RECT6(X0, Y0, X1, Y1, COLOR)                       \
    { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, (COLOR) },     \
        { (X1) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, (COLOR) }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, (COLOR) }, \
        { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, (COLOR) }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, (COLOR) }, \
    {                                                      \
        (X0) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, (COLOR)      \
    }

static const VERTEX QUAD_A[6] = { RECT6(60, 60, 160, 140, COL_WHITE) };
static const VERTEX QUAD_B[6] = { RECT6(220, 60, 320, 140, COL_WHITE) };
static const VERTEX QUAD_C[6] = { RECT6(380, 60, 480, 140, COL_WHITE) };
static const VERTEX QUAD_D[6] = { RECT6(60, 220, 160, 300, COL_WHITE) };
static const VERTEX QUAD_E[6] = { RECT6(220, 220, 320, 300, COL_WHITE) };
static const VERTEX QUAD_F[6] = { RECT6(380, 220, 480, 300, COL_WHITE) };
static const VERTEX QUAD_G[6] = { RECT6(540, 220, 620, 300, COL_WHITE) };
static const VERTEX SHADOW_A[6] = { RECT6(60, 340, 180, 420, COL_WHITE) };
static const VERTEX SHADOW_B[6] = { RECT6(120, 340, 240, 420, COL_WHITE) };

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_blend_constant");

    LPDIRECT3D8 pD3D = Direct3DCreate8(D3D_SDK_VERSION);
    xt_chk("d3d.object_ok", 1, pD3D != NULL);

    D3DPRESENT_PARAMETERS d3dpp;
    ZeroMemory(&d3dpp, sizeof(d3dpp));
    d3dpp.BackBufferWidth = 640;
    d3dpp.BackBufferHeight = 480;
    d3dpp.BackBufferFormat = D3DFMT_X8R8G8B8;
    d3dpp.BackBufferCount = 1;
    d3dpp.EnableAutoDepthStencil = TRUE;
    d3dpp.AutoDepthStencilFormat = D3DFMT_D24S8;
    d3dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;

    D3DDevice* pDevice = NULL;
    HRESULT hr = pD3D->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                    D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                    &d3dpp, &pDevice);
    xt_chk("d3d.device_ok", 1, SUCCEEDED(hr) && pDevice != NULL);
    if(FAILED(hr) || pDevice == NULL)
        xt_end_and_exit();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetRenderState(D3DRS_LIGHTING, FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    D3DDevice_SetVertexShader(FVF_VERTEX);

    // CONSTANTCOLOR, ZERO.
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0xFF204060);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_CONSTANTCOLOR);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_A,
                             sizeof(VERTEX));

    // INVCONSTANTCOLOR, ZERO.
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_INVCONSTANTCOLOR);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_B,
                             sizeof(VERTEX));

    // CONSTANTALPHA, INVCONSTANTALPHA with a = 128/255.
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0x80000000);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_CONSTANTALPHA);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVCONSTANTALPHA);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_C,
                             sizeof(VERTEX));

    // Same factors with a = 64/255.
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0x40000000);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_D,
                             sizeof(VERTEX));

    // INVCONSTANTALPHA, ZERO with a = 128/255.
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0x80000000);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_INVCONSTANTALPHA);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_E,
                             sizeof(VERTEX));

    // CONSTANTCOLOR, INVCONSTANTCOLOR.
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0xFF103030);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_CONSTANTCOLOR);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVCONSTANTCOLOR);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_F,
                             sizeof(VERTEX));

    // Ordinary factors ignore the blend colour.
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ZERO);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_G,
                             sizeof(VERTEX));

    // Reject covered pixels before multiplying the destination by 144/255.
    D3DDevice_Clear(0, NULL, D3DCLEAR_STENCIL, 0, 1.0f, 0);
    D3DDevice_SetRenderState(D3DRS_STENCILENABLE, TRUE);
    D3DDevice_SetRenderState(D3DRS_STENCILREF, 1);
    D3DDevice_SetRenderState(D3DRS_STENCILFUNC, D3DCMP_NOTEQUAL);
    D3DDevice_SetRenderState(D3DRS_STENCILPASS, D3DSTENCILOP_REPLACE);
    D3DDevice_SetRenderState(D3DRS_BLENDCOLOR, 0x90000000);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_CONSTANTALPHA);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, SHADOW_A, sizeof(VERTEX));
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, SHADOW_B, sizeof(VERTEX));

    // Single readback at the end.
    D3DSurface* pBB = D3DDevice_GetBackBuffer2(0);
    xt_chk("d3d.backbuffer_ok", 1, pBB != NULL);
    if(pBB != NULL)
    {
        D3DLOCKED_RECT lr;
        lr.pBits = NULL;
        D3DSurface_LockRect(pBB, &lr, NULL, D3DLOCK_READONLY);
        xt_chk("d3d.lock_ok", 1, lr.pBits != NULL);
        if(lr.pBits != NULL)
        {
            xt_chk_u32("blendconst.constantcolor", 0x00204060,
                       read_pixel(lr.pBits, lr.Pitch, 110, 100));
            xt_chk_u32("blendconst.invconstantcolor", 0x00DFBF9F,
                       read_pixel(lr.pBits, lr.Pitch, 270, 100));
            xt_chk_u32("blendconst.constantalpha_128", 0x008080FF,
                       read_pixel(lr.pBits, lr.Pitch, 430, 100));
            xt_chk_u32("blendconst.constantalpha_64", 0x004040FF,
                       read_pixel(lr.pBits, lr.Pitch, 110, 260));
            xt_chk_u32("blendconst.invconstantalpha_128", 0x007F7F7F,
                       read_pixel(lr.pBits, lr.Pitch, 270, 260));
            xt_chk_u32("blendconst.color_over_inverse", 0x001030FF,
                       read_pixel(lr.pBits, lr.Pitch, 430, 260));
            xt_chk_u32("blendconst.one_zero_ignores_color", 0x00FFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 580, 260));
            xt_chk_u32("blendconst.clear_untouched", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 440));
            xt_chk_u32("blendconst.shadow_single", 0x90, read_pixel(lr.pBits, lr.Pitch, 90, 380));
            xt_chk_u32("blendconst.shadow_overlap", 0x90, read_pixel(lr.pBits, lr.Pitch, 150, 380));
            xt_chk_u32("blendconst.shadow_second", 0x90, read_pixel(lr.pBits, lr.Pitch, 210, 380));
        }
    }

    xt_end_and_exit();
}
