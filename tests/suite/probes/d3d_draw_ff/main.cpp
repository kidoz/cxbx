// d3d_draw_ff -- pixel-exact verification that an unlit fixed-function XYZ
// stream draws through each of the four HLE draw calls. The emulator-owned
// device has no fixed-function vertex stage, so the transform
// clip = v * WORLD * VIEW * PROJECTION and the viewport mapping run on the
// CPU; until they did, every such draw that was not pretransformed (XYZRHW)
// was refused with "requires XYZRHW" (Arx Fatalis draws part of its world
// that way).
//
// Every shape below is a rectangle in object space, rotated a quarter turn
// by its world matrix and placed in front of a camera four units down +z
// (view = translate(0, 0, 4); projection: 90-degree vertical field of view,
// 4:3 aspect, near 1, far 101). On the 640x480 backbuffer one object unit is
// then 60 pixels, x to the right and y up: a vertex at world (X, Y) lands on
// screen pixel (320 + 60X, 240 - 60Y).
//
// Layout drawn onto a blue clear:
//   140..260 x 90..150     red     DrawVertices, rectangle 60x120 rotated
//                          to 120x60 (six vertices after a six-vertex gap)
//   380..500 x 90..150     green   DrawIndexedVertices, same rectangle,
//                          indices through a 6-byte index offset
//   500..620 x 210..270    green   DrawIndexedVertices with base vertex 12
//   140..260 x 330..390    yellow  DrawVerticesUP, same rectangle
//   380..500 x 330..390    white   DrawIndexedVerticesUP, same rectangle
//   260..380 x 120..360    cyan    DrawIndexedVerticesUP quad list,
//                          rectangle 240x120 rotated to 120x240
//     70..130 x 150..210   magenta DrawVerticesUP after SetViewport restricts
//                          the viewport to 0..320 x 0..240 (half scale)
//   everything else         stays blue (untouched clear)
//
// The "rotated" samples sit inside each rectangle's rotated extent and
// outside its unrotated one; the viewport sample sits where the draw only
// lands when the live viewport scales it.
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
static const D3DCOLOR COL_CYAN = 0xFF00FFFF;
static const D3DCOLOR COL_MAGENTA = 0xFFFF00FF;

struct VERTEX
{
    float x, y, z;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZ | D3DFVF_DIFFUSE)

// Each registered buffer is one contiguous block: the object, then its data.
#define VB_DATA_OFFSET 128
#define IB_DATA_OFFSET 128

// Tall rectangle: x -0.5..0.5, y -1..1 (60x120 pixels unrotated).
#define TALL_RECT(COLOR)                                            \
    { -0.5f, -1.0f, 0.0f, COLOR }, { 0.5f, -1.0f, 0.0f, COLOR },    \
        { 0.5f, 1.0f, 0.0f, COLOR }, { -0.5f, -1.0f, 0.0f, COLOR }, \
        { 0.5f, 1.0f, 0.0f, COLOR },                                \
    {                                                               \
        -0.5f, 1.0f, 0.0f, COLOR                                    \
    }

// Six vertices the red rectangle starts after (StartVertex = 6).
static const VERTEX VERTICES[18] = {
    TALL_RECT(COL_CLEAR),
    TALL_RECT(COL_RED),
    TALL_RECT(COL_GREEN),
};

// Three unused indices, then the green rectangle (drawn from byte offset 6).
static const WORD INDICES[15] = {
    0,
    0,
    0,
    12,
    13,
    14,
    15,
    16,
    17,
    // Same vertices with SetIndices base 12 and a byte offset of 18.
    0,
    1,
    2,
    3,
    4,
    5,
};

static const VERTEX UP_YELLOW[6] = { TALL_RECT(COL_YELLOW) };
static const VERTEX UP_WHITE[6] = { TALL_RECT(COL_WHITE) };
static const WORD UP_LIST_INDICES[6] = { 0, 1, 2, 3, 4, 5 };

// Wide rectangle x -2..2, y -1..1 (240x120 pixels unrotated), quad list.
static const VERTEX UP_CYAN[4] = {
    { -2.0f, -1.0f, 0.0f, COL_CYAN },
    { 2.0f, -1.0f, 0.0f, COL_CYAN },
    { 2.0f, 1.0f, 0.0f, COL_CYAN },
    { -2.0f, 1.0f, 0.0f, COL_CYAN },
};
static const WORD UP_CYAN_INDICES[4] = { 0, 1, 2, 3 };

// Unit square x -1..1, y -1..1 (120x120 pixels at full scale).
static const VERTEX UP_MAGENTA[6] = {
    { -1.0f, -1.0f, 0.0f, COL_MAGENTA },
    { 1.0f, -1.0f, 0.0f, COL_MAGENTA },
    { 1.0f, 1.0f, 0.0f, COL_MAGENTA },
    { -1.0f, -1.0f, 0.0f, COL_MAGENTA },
    { 1.0f, 1.0f, 0.0f, COL_MAGENTA },
    { -1.0f, 1.0f, 0.0f, COL_MAGENTA },
};

// Row-vector world matrices: a quarter turn about z, then a translation.
// (x, y) maps to (dx - y, dy + x).
#define WORLD_QUARTER_TURN(DX, DY)   \
    {                                \
        { 0.0f, 1.0f, 0.0f, 0.0f },  \
        { -1.0f, 0.0f, 0.0f, 0.0f }, \
        { 0.0f, 0.0f, 1.0f, 0.0f },  \
        { (DX), (DY), 0.0f, 1.0f }   \
    }

// Camera four units down -z.
static const float VIEW[4][4] = {
    { 1.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 1.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 1.0f, 0.0f },
    { 0.0f, 0.0f, 4.0f, 1.0f },
};

// Left-handed perspective: x scaled by the 4:3 aspect, w = z_view,
// near 1 and far 101 mapped to 0..1.
static const float PROJECTION[4][4] = {
    { 0.75f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 1.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 1.01f, 1.0f },
    { 0.0f, 0.0f, -1.01f, 0.0f },
};

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_draw_ff");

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
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_VERTEX, D3DPOOL_DEFAULT,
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
    // Unlit: the diffuse colour is the final colour (the Xbox default, made
    // explicit so the probe states its own contract).
    D3DDevice_SetRenderState(D3DRS_LIGHTING, FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetIndices(pIB, 0);
    D3DDevice_SetTransform(D3DTS_VIEW, (const D3DMATRIX*)VIEW);
    D3DDevice_SetTransform(D3DTS_PROJECTION, (const D3DMATRIX*)PROJECTION);

    // DrawVertices: the red rectangle starts at vertex 6.
    static const float WORLD_RED[4][4] = WORLD_QUARTER_TURN(-2.0f, 2.0f);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_RED);
    D3DDevice_DrawVertices(D3DPT_TRIANGLELIST, 6, 6);

    // DrawIndexedVertices: the green rectangle's indices sit behind three
    // unused ones (byte offset 6).
    static const float WORLD_GREEN[4][4] = WORLD_QUARTER_TURN(2.0f, 2.0f);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_GREEN);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)6);

    static const float WORLD_BASE[4][4] = WORLD_QUARTER_TURN(4.0f, 0.0f);
    D3DDevice_SetIndices(pIB, 12);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_BASE);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)18);
    D3DDevice_SetIndices(pIB, 0);

    // DrawVerticesUP.
    static const float WORLD_YELLOW[4][4] = WORLD_QUARTER_TURN(-2.0f, -2.0f);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_YELLOW);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, UP_YELLOW,
                             sizeof(VERTEX));

    // DrawIndexedVerticesUP, triangle list.
    static const float WORLD_WHITE[4][4] = WORLD_QUARTER_TURN(2.0f, -2.0f);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_WHITE);
    D3DDevice_DrawIndexedVerticesUP(D3DPT_TRIANGLELIST, 6, UP_LIST_INDICES,
                                    UP_WHITE, sizeof(VERTEX));

    // DrawIndexedVerticesUP, quad list: the quarter turn about the origin
    // makes the wide rectangle tall.
    static const float WORLD_CYAN[4][4] = WORLD_QUARTER_TURN(0.0f, 0.0f);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_CYAN);
    D3DDevice_DrawIndexedVerticesUP(D3DPT_QUADLIST, 4, UP_CYAN_INDICES,
                                    UP_CYAN, sizeof(VERTEX));

    // A live viewport: half scale, top-left quadrant. The magenta square is
    // placed for it: at full scale it would cover the yellow rectangle.
    D3DVIEWPORT8 viewport;
    viewport.X = 0;
    viewport.Y = 0;
    viewport.Width = 320;
    viewport.Height = 240;
    viewport.MinZ = 0.0f;
    viewport.MaxZ = 1.0f;
    D3DDevice_SetViewport(&viewport);
    static const float WORLD_MAGENTA[4][4] = WORLD_QUARTER_TURN(-2.0f, -2.0f);
    // A standalone layout selects fixed-function processing through its
    // Xbox register assignments when bound with SetVertexShader.
    const DWORD layout[] = {
        D3DVSD_STREAM(0), D3DVSD_REG(0, D3DVSDT_FLOAT3),
        D3DVSD_REG(3, D3DVSDT_D3DCOLOR), D3DVSD_END()
    };
    DWORD handle = 0;
    hr = D3DDevice_CreateVertexShader(layout, NULL, &handle, 0);
    xt_chk("ff.layout", 1, SUCCEEDED(hr) && handle != 0);
    D3DDevice_SetVertexShader(handle);
    D3DDevice_SetTransform(D3DTS_WORLD, (const D3DMATRIX*)WORLD_MAGENTA);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, UP_MAGENTA,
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
            xt_chk_u32("ff.drawvertices_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 120));
            xt_chk_u32("ff.drawvertices_rotated_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 150, 120));
            xt_chk_u32("ff.clear_above_drawvertices", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 80));
            xt_chk_u32("ff.drawindexed_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 120));
            xt_chk_u32("ff.drawindexed_rotated_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 490, 120));
            xt_chk_u32("ff.drawindexed_base", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 560, 240));
            xt_chk_u32("ff.drawindexed_rotated_base", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 610, 240));
            xt_chk_u32("ff.clear_above_drawindexed", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 80));
            xt_chk_u32("ff.drawverticesup_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 360));
            xt_chk_u32("ff.drawverticesup_rotated_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 150, 360));
            xt_chk_u32("ff.clear_above_drawverticesup", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 200, 320));
            xt_chk_u32("ff.drawindexedup_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 360));
            xt_chk_u32("ff.drawindexedup_rotated_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 490, 360));
            xt_chk_u32("ff.clear_above_drawindexedup", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 440, 320));
            xt_chk_u32("ff.drawindexedup_quad_cyan", COL_CYAN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 240));
            xt_chk_u32("ff.drawindexedup_quad_rotated_cyan", COL_CYAN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 350));
            xt_chk_u32("ff.clear_beside_quad", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 210, 240));
            xt_chk_u32("ff.viewport_magenta", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 100, 180));
            xt_chk_u32("ff.viewport_left_magenta", COL_MAGENTA & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 75, 180));
            xt_chk_u32("ff.clear_right_of_viewport_draw", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 140, 180));
        }
    }

    xt_end_and_exit();
}
