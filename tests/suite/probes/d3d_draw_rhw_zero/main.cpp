// d3d_draw_rhw_zero -- pixel-exact verification that a pretransformed
// (XYZRHW) vertex whose reciprocal-w is 0 draws at its screen coordinates
// exactly like one with rhw 1, through DrawVerticesUP, DrawVertices,
// DrawIndexedVerticesUP and DrawIndexedVertices.
//
// Arx Fatalis draws its menu text this way: every glyph vertex is
// (x, y, 0, 0, colour, u, v) -- the z and rhw fields are stored from a zeroed
// xmm register -- while its full-screen quads carry rhw 1, and the text has
// to land on the same pixel grid as those quads. The backend's fixed-function
// vertex shader formed the clip w as 1 / rhw; for rhw 0 every clip component
// came out infinite or NaN and the whole menu strip (396 quads a frame) drew
// nothing, which is the black menu from the frame the menu starts.
//
// Every vertex below is Arx Fatalis' layout: FVF_XYZRHW | D3DFVF_DIFFUSE |
// D3DFVF_TEX1, 28 bytes, z 0. No texture is bound and the colour stages
// select the diffuse colour, so the texcoord set only exercises the layout.
//
// Layout drawn onto a blue clear:
//   140..260 x 90..150     green   DrawVerticesUP: red with rhw 1 first,
//                           then green with rhw 0 over the same rectangle
//   380..500 x 90..150     yellow  DrawVertices quad list from a registered
//                           vertex buffer, rhw 0 (Arx Fatalis' call shape)
//   140..260 x 330..390    white   DrawIndexedVerticesUP quad list, rhw 0
//   300..340 x 220..260    magenta DrawIndexedVertices triangle list from
//                           the registered buffers, rhw 0
//   everything else        stays blue (untouched clear)
//
// The green rectangle is sampled at its four corner pixels: a rhw 0 mapping
// that shifted or scaled the quad would leave the red rhw 1 rectangle (or
// the clear) showing at a corner.
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_YELLOW = 0xFFFFFF00;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;
static const D3DCOLOR COL_MAGENTA = 0xFFFF00FF;

// Arx Fatalis' pretransformed vertex: position with rhw, diffuse colour,
// one texcoord set (28 bytes).
struct RHW_VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};
#define FVF_RHW_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

// A rectangle covering the pixels X0..X1-1 x Y0..Y1-1, as a triangle list.
// RHW is a compile-time constant so the rhw 0 streams hold literal zeros.
#define RECT6(X0, Y0, X1, Y1, RHW, COLOR)                               \
    { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, (RHW), (COLOR), 0.0f, 0.0f },     \
        { (X1) + 0.0f, (Y0) + 0.0f, 0.0f, (RHW), (COLOR), 1.0f, 0.0f }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, (RHW), (COLOR), 1.0f, 1.0f }, \
        { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, (RHW), (COLOR), 0.0f, 0.0f }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, (RHW), (COLOR), 1.0f, 1.0f }, \
        { (X0) + 0.0f, (Y1) + 0.0f, 0.0f, (RHW), (COLOR), 0.0f, 1.0f }

// A rectangle as one quad (quad list: x0y0, x1y0, x1y1, x0y1).
#define QUAD4(X0, Y0, X1, Y1, RHW, COLOR)                               \
    { (X0) + 0.0f, (Y0) + 0.0f, 0.0f, (RHW), (COLOR), 0.0f, 0.0f },     \
        { (X1) + 0.0f, (Y0) + 0.0f, 0.0f, (RHW), (COLOR), 1.0f, 0.0f }, \
        { (X1) + 0.0f, (Y1) + 0.0f, 0.0f, (RHW), (COLOR), 1.0f, 1.0f }, \
        { (X0) + 0.0f, (Y1) + 0.0f, 0.0f, (RHW), (COLOR), 0.0f, 1.0f }

static const RHW_VERTEX UP_RED_RHW1[6] = { RECT6(140, 90, 260, 150, 1.0f, COL_RED) };
static const RHW_VERTEX UP_GREEN_RHW0[6] = { RECT6(140, 90, 260, 150, 0.0f, COL_GREEN) };
static const RHW_VERTEX UP_WHITE_RHW0[4] = { QUAD4(140, 330, 260, 390, 0.0f, COL_WHITE) };
static const WORD UP_QUAD_INDICES[4] = { 0, 1, 2, 3 };

// The registered vertex buffer: the yellow quad, then the magenta rectangle.
static const RHW_VERTEX VERTICES[10] = {
    QUAD4(380, 90, 500, 150, 0.0f, COL_YELLOW),
    RECT6(300, 220, 340, 260, 0.0f, COL_MAGENTA),
};
// Three unused indices, then the magenta rectangle (byte offset 6).
static const WORD INDICES[9] = {
    0,
    0,
    0,
    4,
    5,
    6,
    7,
    8,
    9,
};

// Each registered buffer is one contiguous block: the object, then its data.
#define VB_DATA_OFFSET 128
#define IB_DATA_OFFSET 128

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_draw_rhw_zero");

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

    const UINT vbBytes = VB_DATA_OFFSET + sizeof(VERTICES);
    BYTE* vbBlock = (BYTE*)D3D_AllocContiguousMemory(vbBytes,
                                                     D3DTEXTURE_ALIGNMENT);
    const UINT ibBytes = IB_DATA_OFFSET + sizeof(INDICES);
    BYTE* ibBlock = (BYTE*)D3D_AllocContiguousMemory(ibBytes,
                                                     D3DTEXTURE_ALIGNMENT);
    xt_chk("d3d.blocks_ok", 1, vbBlock != NULL && ibBlock != NULL);
    if(vbBlock == NULL || ibBlock == NULL)
        xt_end_and_exit();

    ZeroMemory(vbBlock, VB_DATA_OFFSET);
    CopyMemory(vbBlock + VB_DATA_OFFSET, VERTICES, sizeof(VERTICES));
    ZeroMemory(ibBlock, IB_DATA_OFFSET);
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES, sizeof(INDICES));

    IDirect3DVertexBuffer8* pVB = (IDirect3DVertexBuffer8*)vbBlock;
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_RHW_VERTEX, D3DPOOL_DEFAULT,
                            pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, vbBlock);
    IDirect3DIndexBuffer8* pIB = (IDirect3DIndexBuffer8*)ibBlock;
    XGSetIndexBufferHeader(sizeof(INDICES), 0, D3DFMT_INDEX16,
                           D3DPOOL_DEFAULT, pIB, IB_DATA_OFFSET);
    D3DIndexBuffer_Register(pIB, ibBlock);
    xt_chk("d3d.register_ok", 1, pVB->Data != 0 && pIB->Data != 0);
    if(pVB->Data == 0 || pIB->Data == 0)
        xt_end_and_exit();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    // Unlit and untextured: the diffuse colour is the final colour.
    D3DDevice_SetRenderState(D3DRS_LIGHTING, FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShader(FVF_RHW_VERTEX);
    D3DDevice_SetStreamSource(0, pVB, sizeof(RHW_VERTEX));
    D3DDevice_SetIndices(pIB, 0);

    // DrawVerticesUP: the rhw 1 reference, then the rhw 0 rectangle over it.
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, UP_RED_RHW1,
                             sizeof(RHW_VERTEX));
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, UP_GREEN_RHW0,
                             sizeof(RHW_VERTEX));

    // DrawVertices: a quad list from the registered vertex buffer.
    D3DDevice_DrawVertices(D3DPT_QUADLIST, 0, 4);

    // DrawIndexedVerticesUP: a quad list.
    D3DDevice_DrawIndexedVerticesUP(D3DPT_QUADLIST, 4, UP_QUAD_INDICES,
                                    UP_WHITE_RHW0, sizeof(RHW_VERTEX));

    // DrawIndexedVertices: the magenta rectangle's indices sit behind three
    // unused ones (byte offset 6).
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)6);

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
            // The rhw 0 rectangle covers the rhw 1 one exactly.
            xt_chk_u32("rhw.up_overdraw_center_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 120));
            xt_chk_u32("rhw.up_overdraw_topleft_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 140, 90));
            xt_chk_u32("rhw.up_overdraw_topright_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 259, 90));
            xt_chk_u32("rhw.up_overdraw_bottomleft_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 140, 149));
            xt_chk_u32("rhw.up_overdraw_bottomright_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 259, 149));
            xt_chk_u32("rhw.up_clear_left_of_overdraw", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 139, 120));
            xt_chk_u32("rhw.up_clear_right_of_overdraw", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 260, 120));
            xt_chk_u32("rhw.up_clear_above_overdraw", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 80));
            xt_chk_u32("rhw.up_clear_below_overdraw", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 150));
            // DrawVertices quad list from the vertex buffer.
            xt_chk_u32("rhw.drawvertices_quad_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 120));
            xt_chk_u32("rhw.drawvertices_quad_topleft_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 380, 90));
            xt_chk_u32("rhw.drawvertices_quad_bottomright_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 499, 149));
            xt_chk_u32("rhw.clear_left_of_quad", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 379, 120));
            xt_chk_u32("rhw.clear_below_quad", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 150));
            // DrawIndexedVerticesUP quad list.
            xt_chk_u32("rhw.drawindexedup_quad_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 360));
            xt_chk_u32("rhw.drawindexedup_quad_bottomleft_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 140, 389));
            xt_chk_u32("rhw.drawindexedup_quad_topright_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 259, 330));
            xt_chk_u32("rhw.clear_above_indexedup_quad", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 320));
            // DrawIndexedVertices from the registered buffers.
            xt_chk_u32("rhw.drawindexed_magenta", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 240));
            xt_chk_u32("rhw.drawindexed_topleft_magenta", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 300, 220));
            xt_chk_u32("rhw.drawindexed_bottomright_magenta", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 339, 259));
            xt_chk_u32("rhw.clear_right_of_indexed", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 340, 240));
        }
    }

    xt_end_and_exit();
}
