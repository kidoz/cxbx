// d3d_blend_op -- pixel-exact verification that the Xbox D3DBLENDOP values
// reach the backend's blend equation. EmuXB2PC_D3DBLENDOP converted only
// D3DBLENDOP_ADD and ended the emulator on any other value, so a title's
// first SUBTRACT, REVSUBTRACT, MIN or MAX terminated the process.
//
// Every rectangle below blends src (0x10, 0x30, 0x50) over dst
// (0x40, 0x40, 0x40) -- a gray clear -- with SRCBLEND ONE and DESTBLEND ONE,
// so each pixel is the blend operation itself:
//   60..160 x 60..140     0x00507090   ADD:          dst + src
//   220..320 x 60..140    0x00000010   SUBTRACT:     src - dst, clamped at 0
//   380..480 x 60..140    0x00301000   REVSUBTRACT:  dst - src
// (D3DBLENDOP_SUBTRACT is "Source - Destination" and REVSUBTRACT is
// "Destination - Source", per the XDK documentation.)
//   60..160 x 220..300    0x00103040   MIN
//   220..320 x 220..300   0x00404050   MAX
//   everything else       stays gray (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF404040;
static const D3DCOLOR COL_SRC = 0xFF103050; // r 0x10, g 0x30, b 0x50

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

// A rectangle covering the pixels X0..X1-1 x Y0..Y1-1, as a triangle list.
#define RECT6(X0, Y0, X1, Y1)                              \
    { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, COL_SRC },     \
        { (X1) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, COL_SRC }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, COL_SRC }, \
        { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, 1.0f, COL_SRC }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, COL_SRC }, \
    {                                                      \
        (X0) + 0.0f, (Y1) + 0.0f, 0.0f, 1.0f, COL_SRC      \
    }

static const VERTEX QUAD_ADD[6] = { RECT6(60, 60, 160, 140) };
static const VERTEX QUAD_SUBTRACT[6] = { RECT6(220, 60, 320, 140) };
static const VERTEX QUAD_REVSUBTRACT[6] = { RECT6(380, 60, 480, 140) };
static const VERTEX QUAD_MIN[6] = { RECT6(60, 220, 160, 300) };
static const VERTEX QUAD_MAX[6] = { RECT6(220, 220, 320, 300) };

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_blend_op");

    LPDIRECT3D8 pD3D = Direct3DCreate8(D3D_SDK_VERSION);
    xt_chk("d3d.object_ok", 1, pD3D != NULL);

    D3DPRESENT_PARAMETERS d3dpp;
    ZeroMemory(&d3dpp, sizeof(d3dpp));
    d3dpp.BackBufferWidth = 640;
    d3dpp.BackBufferHeight = 480;
    d3dpp.BackBufferFormat = D3DFMT_X8R8G8B8;
    d3dpp.BackBufferCount = 1;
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
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
    D3DDevice_SetVertexShader(FVF_VERTEX);

    D3DDevice_SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_ADD,
                             sizeof(VERTEX));

    D3DDevice_SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_SUBTRACT);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_SUBTRACT,
                             sizeof(VERTEX));

    D3DDevice_SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_REVSUBTRACT);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_REVSUBTRACT,
                             sizeof(VERTEX));

    D3DDevice_SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_MIN);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_MIN,
                             sizeof(VERTEX));

    D3DDevice_SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_MAX);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_MAX,
                             sizeof(VERTEX));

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
            xt_chk_u32("blendop.add", 0x00507090,
                       read_pixel(lr.pBits, lr.Pitch, 110, 100));
            xt_chk_u32("blendop.subtract", 0x00000010,
                       read_pixel(lr.pBits, lr.Pitch, 270, 100));
            xt_chk_u32("blendop.revsubtract", 0x00301000,
                       read_pixel(lr.pBits, lr.Pitch, 430, 100));
            xt_chk_u32("blendop.min", 0x00103040,
                       read_pixel(lr.pBits, lr.Pitch, 110, 260));
            xt_chk_u32("blendop.max", 0x00404050,
                       read_pixel(lr.pBits, lr.Pitch, 270, 260));
            xt_chk_u32("blendop.clear_untouched", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 600, 440));
            // Each blend stays local to its own draw: the next rectangle
            // starts from the clear again.
            xt_chk_u32("blendop.subtract_corner", 0x00000010,
                       read_pixel(lr.pBits, lr.Pitch, 319, 60));
            xt_chk_u32("blendop.clear_between", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 190, 100));
        }
    }

    xt_end_and_exit();
}
