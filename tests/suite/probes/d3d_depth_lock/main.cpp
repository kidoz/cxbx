// d3d_depth_lock -- pixel-exact verification that a LockRect of the depth
// surface leaves the depth buffer as the Xbox leaves it. On the console a
// lock is a plain mapping of the surface memory: a read-only lock cannot
// change it, a write is visible to the very next draw and touches only what
// was written, and a D24S8 depth is the low 24 bits of each dword. The
// staged depth lock handed the guest a zero-filled buffer, mirrored every
// commit of it as a depth clear to 0 -- including commits of read-only locks
// (Arx Fatalis locks five 7x7 pixel rectangles read-only in every menu
// frame) -- and read a uniform fill as the bits of a float.
//
// The emulator commits a staged lock at the next lock, so a case ends with
// one more read-only lock where the commit matters. The depth buffer is
// cleared to 1 and a gray quad is drawn at z 0.5; every check then draws
// into its own 80 pixel band (x 0..640, eight bands), all depth tested:
//   A  read-only lock twice                     green EQUAL 0.5 lands
//   B  writable lock, nothing written;
//      read-only once                           magenta EQUAL 0.5 lands
//   C  fill 0x00FFFFFF (depth 1.0)              yellow LESS 0.75 lands at once
//   D  read-only once                           red LESS 0.25 lands, white LESS 1.0 does not
//   E  fill 0x00800000 (depth 0.5)              cyan LESS 0.49 lands at once, white LESS 0.51 does not
//   F  read-only once                           orange LESS 0.49 lands, white LESS 0.51 does not
//   G  fill 0x00FFFFFF, read-only, then a lock of x 560..640 filled with
//      0xFF800000 (stencil 0xFF, depth 0.5), read-only once:
//                                               pink LESS 0.75 over x 480..640 lands only outside the rectangle
//   H                                            purple LESS 0.49 lands, white LESS 0.51 does not
//   I  lock of x 400..409, y 100..109 (9 pixels wide, even x) filled with 0
//      (depth 0), read-only once:            white LESS 0.5 lands beside the rectangle, not inside
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_GRAY = 0xFF404040;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_MAGENTA = 0xFFFF00FF;
static const D3DCOLOR COL_YELLOW = 0xFFFFFF00;
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;
static const D3DCOLOR COL_CYAN = 0xFF00FFFF;
static const D3DCOLOR COL_ORANGE = 0xFFFF8000;
static const D3DCOLOR COL_PINK = 0xFFFF8080;
static const D3DCOLOR COL_PURPLE = 0xFF8000FF;

#define BAND_WIDTH 80

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

// A quad over the pixels x0..x1-1, y0..y1-1.
static void draw_quad(int x0, int y0, int x1, int y1, float z, D3DCOLOR color)
{
    VERTEX quad[6] = {
        { (float)x0, (float)y0, z, 1.0f, color },
        { (float)x1, (float)y0, z, 1.0f, color },
        { (float)x0, (float)y1, z, 1.0f, color },
        { (float)x1, (float)y0, z, 1.0f, color },
        { (float)x1, (float)y1, z, 1.0f, color },
        { (float)x0, (float)y1, z, 1.0f, color },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, quad, sizeof(VERTEX));
}

// A full-height quad over the pixels x0..x1-1.
static void draw_band(int x0, int x1, float z, D3DCOLOR color)
{
    draw_quad(x0, 0, x1, 480, z, color);
}

// Arx Fatalis' cursor pick: a 7x7 rectangle, locked read-only.
static const RECT PICK_RECT = { 317, 237, 324, 244 };

// A read-only lock of the pick rectangle.
static HRESULT depth_lock_readonly(D3DSurface* pSurface)
{
    D3DLOCKED_RECT lr;
    lr.pBits = NULL;
    HRESULT hr = IDirect3DSurface8_LockRect(pSurface, &lr, &PICK_RECT,
                                            D3DLOCK_READONLY | D3DLOCK_TILED);
    IDirect3DSurface8_UnlockRect(pSurface);
    return hr;
}

// A writable lock of the whole surface through which nothing is written.
static HRESULT depth_lock_unwritten(D3DSurface* pSurface)
{
    D3DLOCKED_RECT lr;
    lr.pBits = NULL;
    HRESULT hr = IDirect3DSurface8_LockRect(pSurface, &lr, NULL, D3DLOCK_TILED);
    IDirect3DSurface8_UnlockRect(pSurface);
    return hr;
}

// A writable lock whose every dword is set to value: of the whole surface
// (the 640x480 a title knows it built), or of one rectangle. The locked
// pointer addresses the first pixel of what was locked.
static HRESULT depth_lock_fill(D3DSurface* pSurface, const RECT* pRect, DWORD value)
{
    const int width = pRect ? pRect->right - pRect->left : 640;
    const int height = pRect ? pRect->bottom - pRect->top : 480;
    D3DLOCKED_RECT lr;
    lr.pBits = NULL;
    HRESULT hr = IDirect3DSurface8_LockRect(pSurface, &lr, pRect, D3DLOCK_TILED);
    if(SUCCEEDED(hr) && lr.pBits != NULL)
    {
        for(int y = 0; y < height; ++y)
        {
            DWORD* row = (DWORD*)((BYTE*)lr.pBits + y * lr.Pitch);
            for(int x = 0; x < width; ++x)
            {
                row[x] = value;
            }
        }
    }
    IDirect3DSurface8_UnlockRect(pSurface);
    return hr;
}

static const RECT FILL_RECT = { 7 * BAND_WIDTH, 0, 8 * BAND_WIDTH, 480 };
static const RECT ZERO_RECT = { 400, 100, 409, 109 };

void __cdecl main()
{
    xt_begin("d3d_depth_lock");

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
    D3DDevice_SetRenderState_ZEnable(TRUE);
    D3DDevice_SetRenderState(D3DRS_LIGHTING, FALSE);
    D3DDevice_SetRenderState(D3DRS_ZWRITEENABLE, TRUE);
    D3DDevice_SetVertexShader(FVF_VERTEX);

    // Depth 0.5 everywhere; no later draw writes depth.
    draw_band(0, 640, 0.5f, COL_GRAY);
    D3DDevice_SetRenderState(D3DRS_ZWRITEENABLE, FALSE);

    // A: a read-only lock cannot change the depth buffer. The second lock
    // commits the first.
    xt_chk("depthlock.readonly_hr", 1, SUCCEEDED(depth_lock_readonly(pDSSurf)));
    depth_lock_readonly(pDSSurf);
    D3DDevice_SetRenderState(D3DRS_ZFUNC, D3DCMP_EQUAL);
    draw_band(0 * BAND_WIDTH, 1 * BAND_WIDTH, 0.5f, COL_GREEN);

    // B: nor can a writable lock through which nothing was written (the
    // read-only lock commits it).
    xt_chk("depthlock.unwritten_hr", 1,
           SUCCEEDED(depth_lock_unwritten(pDSSurf)));
    depth_lock_readonly(pDSSurf);
    draw_band(1 * BAND_WIDTH, 2 * BAND_WIDTH, 0.5f, COL_MAGENTA);

    // C, D: a fill is visible to the very next draw; 0x00FFFFFF is depth 1.
    xt_chk("depthlock.fill_full_hr", 1,
           SUCCEEDED(depth_lock_fill(pDSSurf, NULL, 0x00FFFFFF)));
    D3DDevice_SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS);
    draw_band(2 * BAND_WIDTH, 3 * BAND_WIDTH, 0.75f, COL_YELLOW);
    depth_lock_readonly(pDSSurf);
    draw_band(3 * BAND_WIDTH, 4 * BAND_WIDTH, 0.25f, COL_RED);
    draw_band(3 * BAND_WIDTH, 4 * BAND_WIDTH, 1.0f, COL_WHITE);

    // E, F: 0x00800000 is depth 0.5 -- 0.49 passes LESS, 0.51 does not.
    xt_chk("depthlock.fill_half_hr", 1,
           SUCCEEDED(depth_lock_fill(pDSSurf, NULL, 0x00800000)));
    draw_band(4 * BAND_WIDTH, 5 * BAND_WIDTH, 0.49f, COL_CYAN);
    draw_band(4 * BAND_WIDTH, 5 * BAND_WIDTH, 0.51f, COL_WHITE);
    depth_lock_readonly(pDSSurf);
    draw_band(5 * BAND_WIDTH, 6 * BAND_WIDTH, 0.49f, COL_ORANGE);
    draw_band(5 * BAND_WIDTH, 6 * BAND_WIDTH, 0.51f, COL_WHITE);

    // G, H: a rectangle fill touches only its rectangle. The depth goes back
    // to 1, then 0xFF800000 (the stencil byte is not depth: depth 0.5) is
    // written through a lock of the last band.
    depth_lock_fill(pDSSurf, NULL, 0x00FFFFFF);
    depth_lock_readonly(pDSSurf);
    xt_chk("depthlock.fill_rect_hr", 1,
           SUCCEEDED(depth_lock_fill(pDSSurf, &FILL_RECT, 0xFF800000)));
    depth_lock_readonly(pDSSurf);
    draw_band(6 * BAND_WIDTH, 8 * BAND_WIDTH, 0.75f, COL_PINK);
    draw_band(7 * BAND_WIDTH, 8 * BAND_WIDTH, 0.49f, COL_PURPLE);
    draw_band(7 * BAND_WIDTH, 8 * BAND_WIDTH, 0.51f, COL_WHITE);

    // I: depth 0 written through a lock of a 9 pixel wide rectangle at an
    // even x. The depth is 1 there since the G fill: white LESS 0.5 lands
    // beside the rectangle and is blocked inside it.
    xt_chk("depthlock.fill_zero_rect_hr", 1,
           SUCCEEDED(depth_lock_fill(pDSSurf, &ZERO_RECT, 0x00000000)));
    depth_lock_readonly(pDSSurf);
    draw_quad(ZERO_RECT.left - 20, ZERO_RECT.top - 10, ZERO_RECT.right + 21,
              ZERO_RECT.bottom + 11, 0.5f, COL_WHITE);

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
            xt_chk_u32("depthlock.readonly_keeps_depth", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 40, 240));
            xt_chk_u32("depthlock.unwritten_keeps_depth",
                       COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 120, 240));
            xt_chk_u32("depthlock.fill_full_visible_at_once",
                       COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 240));
            xt_chk_u32("depthlock.fill_full_committed", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 280, 240));
            xt_chk_u32("depthlock.fill_half_visible_at_once",
                       COL_CYAN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 360, 240));
            xt_chk_u32("depthlock.fill_half_committed",
                       COL_ORANGE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 240));
            xt_chk_u32("depthlock.rect_fill_spares_outside",
                       COL_PINK & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 520, 240));
            xt_chk_u32("depthlock.rect_fill_lands_inside",
                       COL_PURPLE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 600, 240));
            xt_chk_u32("depthlock.zero_fill_blocks_inside",
                       COL_ORANGE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 404, 104));
            xt_chk_u32("depthlock.zero_fill_blocks_inside_corner",
                       COL_ORANGE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 408, 108));
            xt_chk_u32("depthlock.zero_fill_lands_beside",
                       COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 390, 104));
            // The bands are full height.
            xt_chk_u32("depthlock.readonly_keeps_depth_top",
                       COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 79, 1));
            xt_chk_u32("depthlock.rect_fill_lands_inside_bottom",
                       COL_PURPLE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 639, 478));
        }
    }

    xt_end_and_exit();
}
