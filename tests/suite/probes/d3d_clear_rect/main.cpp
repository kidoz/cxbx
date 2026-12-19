// d3d_clear_rect -- pixel-exact verification that a Clear with rectangles
// clears only those rectangles, colour and depth alike, clipped to the
// target, at the call's position in the frame. The backend's clear carried
// no rectangles: every rectangular clear wiped the whole target (Arx
// Fatalis clears two rectangles with z 0 in 134 frames of its intro).
//
// The target starts blue with depth 1.0, then:
//   red    100..200 x 100..150   one rectangle
//   green  300..340 and 400..440 x 100..140   two rectangles in one call
//   white  60..200 x 300..420    drawn, then a magenta rectangle
//          100..140 x 320..360   is cleared over it, then a yellow
//          150..170 x 330..350   rectangle is drawn
//   cyan   -20..660 x 440..500   a rectangle reaching past the target
//   white  70 two-pixel stripes  one call: the backend submits rectangles
//          x 8i..8i+2, y 20..40   in chunks of 64, and the list carries an
//                               empty and an off-target rectangle
//   depth  100..200 x 200..250   cleared to 0.0; a full-screen yellow
//                               draw with ZFUNC EQUAL then lands only
//                               where the depth is 0
//   everything else       stays blue
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;
static const D3DCOLOR COL_MAGENTA = 0xFFFF00FF;
static const D3DCOLOR COL_YELLOW = 0xFFFFFF00;
static const D3DCOLOR COL_CYAN = 0xFF00FFFF;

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

static const VERTEX QUAD_WHITE[6] = { RECT6(60, 300, 200, 420, COL_WHITE) };
static const VERTEX QUAD_YELLOW[6] = { RECT6(150, 330, 170, 350, COL_YELLOW) };
// The full-screen depth probe draw: z 0 lands at depth 0.
static const VERTEX QUAD_FULL[6] = { RECT6(0, 0, 640, 480, COL_YELLOW) };

static const D3DRECT RECT_RED = { 100, 100, 200, 150 };
static const D3DRECT RECTS_GREEN[2] = {
    { 300, 100, 340, 140 },
    { 400, 100, 440, 140 },
};
static const D3DRECT RECT_MAGENTA = { 100, 320, 140, 360 };
static const D3DRECT RECT_CYAN = { -20, 440, 660, 500 };
static const D3DRECT RECT_DEPTH = { 100, 200, 200, 250 };
// More rectangles than the backend's 64-rectangle chunk; filled in below.
#define STRIPE_COUNT 70
static D3DRECT RECTS_STRIPES[STRIPE_COUNT];

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_clear_rect");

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

    // Depth surface exactly as a title builds one (see d3d_depth).
    D3DTexture* pDSTex =
        D3DDevice_CreateTexture2(640, 480, 1, 1, D3DUSAGE_DEPTHSTENCIL,
                                 D3DFMT_LIN_D24S8, D3DRTYPE_TEXTURE);
    D3DSurface* pDSSurf = pDSTex ? D3DTexture_GetSurfaceLevel2(pDSTex, 0) : NULL;
    xt_chk("d3d.depth_surface_ok", 1, pDSSurf != NULL);
    if(pDSSurf == NULL)
        xt_end_and_exit();
    D3DDevice_SetRenderTarget(NULL, pDSSurf);

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, COL_CLEAR,
                    1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetRenderState(D3DRS_LIGHTING, FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShader(FVF_VERTEX);

    // One rectangle.
    D3DDevice_Clear(1, &RECT_RED, D3DCLEAR_TARGET, COL_RED, 0.0f, 0);

    // Two rectangles in one call.
    D3DDevice_Clear(2, RECTS_GREEN, D3DCLEAR_TARGET, COL_GREEN, 0.0f, 0);

    // A rectangular clear applies at its call position: it covers what was
    // drawn before it and later draws land on top of it.
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_WHITE,
                             sizeof(VERTEX));
    D3DDevice_Clear(1, &RECT_MAGENTA, D3DCLEAR_TARGET, COL_MAGENTA, 0.0f, 0);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_YELLOW,
                             sizeof(VERTEX));

    // A rectangle reaching past the target is clipped to it.
    D3DDevice_Clear(1, &RECT_CYAN, D3DCLEAR_TARGET, COL_CYAN, 0.0f, 0);

    // One call with more rectangles than the backend clears at once, an
    // empty rectangle (40) and one entirely off the target (41) among them.
    for(int index = 0; index < STRIPE_COUNT; ++index)
    {
        RECTS_STRIPES[index].x1 = index * 8;
        RECTS_STRIPES[index].y1 = 20;
        RECTS_STRIPES[index].x2 = index * 8 + 2;
        RECTS_STRIPES[index].y2 = 40;
    }
    RECTS_STRIPES[40].x2 = RECTS_STRIPES[40].x1;
    RECTS_STRIPES[41].x1 = -30;
    RECTS_STRIPES[41].x2 = -10;
    D3DDevice_Clear(STRIPE_COUNT, RECTS_STRIPES, D3DCLEAR_TARGET, COL_WHITE,
                    0.0f, 0);

    // A depth-only rectangular clear: the full-screen draw with ZFUNC
    // EQUAL lands only where the depth was cleared to 0.
    D3DDevice_Clear(1, &RECT_DEPTH, D3DCLEAR_ZBUFFER, 0, 0.0f, 0);
    D3DDevice_SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    D3DDevice_SetRenderState(D3DRS_ZFUNC, D3DCMP_EQUAL);
    D3DDevice_SetRenderState_ZEnable(TRUE);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, QUAD_FULL,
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
            // One rectangle: inside at both corner pixels, outside on all
            // four sides (x2 and y2 exclusive).
            xt_chk_u32("clearrect.red_topleft", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 100, 100));
            xt_chk_u32("clearrect.red_bottomright", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 199, 149));
            xt_chk_u32("clearrect.blue_right_of_red", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 100));
            xt_chk_u32("clearrect.blue_below_red", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 100, 150));
            xt_chk_u32("clearrect.blue_left_of_red", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 99, 100));
            xt_chk_u32("clearrect.blue_far_from_rects", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 300, 300));
            // Two rectangles in one call.
            xt_chk_u32("clearrect.green_first", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 120));
            xt_chk_u32("clearrect.green_second_corner", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 439, 139));
            xt_chk_u32("clearrect.blue_between_green", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 370, 120));
            // Call position: cleared over the white draw, drawn over.
            xt_chk_u32("clearrect.magenta_over_white", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 120, 340));
            xt_chk_u32("clearrect.white_beside_magenta", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 80, 340));
            xt_chk_u32("clearrect.white_right_of_magenta", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 180, 340));
            xt_chk_u32("clearrect.yellow_over_both", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 160, 340));
            // Clipped to the target.
            xt_chk_u32("clearrect.cyan_clipped_topleft", COL_CYAN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 0, 440));
            xt_chk_u32("clearrect.cyan_clipped_bottomright", COL_CYAN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 639, 479));
            xt_chk_u32("clearrect.blue_above_cyan", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 300, 439));
            // Stripes across the backend's 64-rectangle chunk boundary. The
            // empty and the off-target rectangle are skipped before
            // chunking, so the first chunk holds rectangles 0..65 and the
            // second 66..69.
            xt_chk_u32("clearrect.stripes_first", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 0, 30));
            xt_chk_u32("clearrect.stripes_last_of_first_chunk",
                       COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 521, 30));
            xt_chk_u32("clearrect.stripes_first_of_second_chunk",
                       COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 528, 30));
            xt_chk_u32("clearrect.stripes_last", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 553, 39));
            xt_chk_u32("clearrect.blue_gap_between_chunks",
                       COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 525, 30));
            xt_chk_u32("clearrect.blue_empty_stripe", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 30));
            xt_chk_u32("clearrect.blue_above_stripes", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 0, 19));
            xt_chk_u32("clearrect.blue_right_of_stripes",
                       COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 554, 30));
            // Depth rectangle.
            xt_chk_u32("clearrect.depth_cleared_center", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 150, 225));
            xt_chk_u32("clearrect.depth_cleared_topleft", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 100, 200));
            xt_chk_u32("clearrect.depth_cleared_bottomright", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 199, 249));
            xt_chk_u32("clearrect.blue_right_of_depth_rect", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 225));
            xt_chk_u32("clearrect.blue_above_depth_rect", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 150, 199));
        }
    }

    xt_end_and_exit();
}
