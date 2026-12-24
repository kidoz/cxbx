// d3d_vsh_constants -- pixel-exact verification that vertex shader constants
// reach the program through every XDK setter. A title uploads them one
// vector at a time (SetVertexShaderConstant1), four at a time
// (SetVertexShaderConstant4), any other count through
// SetVertexShaderConstantNotInline, and outside state blocks through the
// Fast variants (SetVertexShaderConstantFast routes a count of one to
// SetVertexShaderConstant1Fast and every other count to
// SetVertexShaderConstantNotInlineFast). The emulator can only run a
// program with the constants it has seen, so each of those entry points
// must reach it; a title calling one it does not intercept draws with
// whatever it set last (Arx Fatalis, Beyond Good & Evil and Need for Speed
// Underground each do).
//
// The program is oPos = v0 * c0..c3 (four dp4: each constant is a column of
// the matrix, so v0.w carries the translation) with the diffuse colour
// passed through. Each triangle is drawn after c0..c3 are cleared and
// uploaded through one setter; with M = diag(0.25, 0.25, 0, 1) and a
// translation (tx, ty), a vertex at (x, y) lands on screen pixel
// (320 + 80x + 320tx, 240 - 60y - 240ty):
//   left     red     c0..c2 as a count of three (NotInline), c3 as a Fast
//                    count of one (Constant1Fast)
//   right    green   c0..c3 as a Fast count of four (NotInlineFast)
//   bottom   yellow  c0..c3 as an ordinary count of four (Constant4)
//   top      white   two inline constant packets through BeginState
// A setter the emulator misses leaves its matrix incomplete -- no clip w --
// so its triangle draws nothing.
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include "cpu_bridge.h"

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_YELLOW = 0xFFFFFF00;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;

struct VERTEX
{
    float x, y, z;
    D3DCOLOR color;
};

// One triangle, 240 pixels wide and 180 tall on screen.
#define TRIANGLE(COLOR)               \
    { -1.5f, -1.5f, 0.0f, COLOR },    \
        { 1.5f, -1.5f, 0.0f, COLOR }, \
    {                                 \
        0.0f, 1.5f, 0.0f, COLOR       \
    }

static const VERTEX TRIANGLE_RED[3] = { TRIANGLE(COL_RED) };
static const VERTEX TRIANGLE_GREEN[3] = { TRIANGLE(COL_GREEN) };
static const VERTEX TRIANGLE_YELLOW[3] = { TRIANGLE(COL_YELLOW) };
static const VERTEX TRIANGLE_WHITE[3] = { TRIANGLE(COL_WHITE) };

// Matrix columns, four floats per constant: c0 = (0.25, 0, 0, tx),
// c1 = (0, 0.25, 0, ty), c2 = (0, 0, 0, 0), c3 = (0, 0, 0, 1).
static const float ROW_W[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
static const float COLUMNS_LEFT_TOP[3][4] = {
    { 0.25f, 0.0f, 0.0f, -0.75f },
    { 0.0f, 0.25f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
};
static const float COLUMNS_RIGHT[4][4] = {
    { 0.25f, 0.0f, 0.0f, 0.75f },
    { 0.0f, 0.25f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 1.0f },
};
static const float COLUMNS_BOTTOM[4][4] = {
    { 0.25f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.25f, 0.0f, -0.6f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 1.0f },
};
static const float COLUMNS_ZERO[4][4] = {
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
};

static void inline_constant(DWORD index, const float* value)
{
    DWORD* push = D3DDevice_BeginState(7);
    if(!push)
    {
        xt_chk("constants.begin_state", 1, 0);
        xt_end_and_exit();
        return;
    }
    *push++ = 0x00041EA4; // SET_TRANSFORM_CONSTANT_LOAD
    *push++ = 96 + index;
    *push++ = 0x00100B80; // SET_TRANSFORM_CONSTANT, four words
    memcpy(push, value, 4 * sizeof(float));
    D3DDevice_EndState(push + 4);
}

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_vsh_constants");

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

    // v0 is the object-space position, v1 the diffuse colour.
    const DWORD declaration[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(0, D3DVSDT_FLOAT3),
        D3DVSD_REG(1, D3DVSDT_D3DCOLOR),
        D3DVSD_END()
    };
    DWORD vertexShader = 0;
    hr = D3DDevice_CreateVertexShader(declaration, g_CpuBridgeShader,
                                      &vertexShader, 0);
    xt_chk("d3d.shader_ok", 1, SUCCEEDED(hr) && vertexShader != 0);
    if(FAILED(hr) || vertexShader == 0)
        xt_end_and_exit();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShader(vertexShader);

    // Left: a count of three, then a Fast count of one.
    D3DDevice_SetVertexShaderConstant4(0, COLUMNS_ZERO);
    D3DDevice_SetVertexShaderConstant(0, COLUMNS_LEFT_TOP, 3);
    D3DDevice_SetVertexShaderConstantFast(3, ROW_W, 1);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, TRIANGLE_RED,
                             sizeof(VERTEX));

    // Right: a Fast count of four.
    D3DDevice_SetVertexShaderConstant4(0, COLUMNS_ZERO);
    D3DDevice_SetVertexShaderConstantFast(0, COLUMNS_RIGHT, 4);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, TRIANGLE_GREEN,
                             sizeof(VERTEX));

    // Bottom: an ordinary count of four.
    D3DDevice_SetVertexShaderConstant4(0, COLUMNS_ZERO);
    D3DDevice_SetVertexShaderConstant(0, COLUMNS_BOTTOM, 4);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, TRIANGLE_YELLOW,
                             sizeof(VERTEX));

    // Both reservations must survive reuse of the push buffer. Without
    // the Y column the triangle collapses and without W it clips away.
    const float topY[4] = { 0.0f, 0.25f, 0.0f, 0.6f };
    D3DDevice_SetVertexShaderConstant4(0, COLUMNS_ZERO);
    D3DDevice_SetVertexShaderConstant(0, COLUMNS_BOTTOM, 1);
    inline_constant(1, topY);
    inline_constant(3, ROW_W);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, TRIANGLE_WHITE,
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
            // Inside each triangle's base half.
            xt_chk_u32("constants.count3_and_fast1_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 80, 300));
            xt_chk_u32("constants.fast4_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 560, 300));
            xt_chk_u32("constants.count4_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 440));
            xt_chk_u32("constants.inline_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 120));
            // Above each apex and between the triangles.
            xt_chk_u32("constants.clear_top", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 200));
            xt_chk_u32("constants.clear_above_left", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 80, 120));
            xt_chk_u32("constants.clear_above_right", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 560, 120));
        }
    }

    xt_end_and_exit();
}
