// d3d_draw_indexed -- pixel-exact verification of the indexed draw path:
// SetStreamSource + SetIndices + DrawIndexedVertices (triangle list), the
// fixed-function geometry path titles use for world geometry.
//
// Layout drawn onto a blue clear (all pretransformed XYZRHW):
//   left  128x128 quad (0..128 x 0..128)    red   via indices [0..5]
//   right 128x128 quad (128..256 x 0..128)  green via indices [6..11],
//   drawn with an index-buffer byte offset of 12 (pIndexData)
//   everything else                          stays blue (untouched clear)
//
// DrawIndexedVerticesUP then covers the user-pointer variant: a yellow
// triangle list and a magenta quad list straight from guest memory (same
// XYZRHW layout), and a cyan quad drawn under a custom vertex shader (clip
// space input on the CPU vertex-shader path, whose stream 0 is the caller's
// block rather than a bound vertex buffer).
//
// Readback discipline: the HLE LockRect leaves the host surface locked, so
// all drawing happens before the single readback at the end (see
// d3d_clear_present).
#include "xdk_xtrace.h"
#include "cpu_bridge.h"

static const D3DCOLOR COL_CLEAR = 0xFF0000FF;   // blue
static const D3DCOLOR COL_LEFT = 0xFFFF0000;    // red
static const D3DCOLOR COL_RIGHT = 0xFF00FF00;   // green
static const D3DCOLOR COL_UP_LIST = 0xFFFFFF00; // yellow
static const D3DCOLOR COL_UP_QUAD = 0xFFFF00FF; // magenta
static const D3DCOLOR COL_UP_VSH = 0xFF00FFFF;  // cyan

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

void __cdecl main()
{
    xt_begin("d3d_draw_indexed");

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

    // Two quads: vertices 0..3 red (left), vertices 4..7 green (right).
    static const VERTEX verts[8] = {
        { 0.0f, 0.0f, 0.0f, 1.0f, COL_LEFT },
        { 128.0f, 0.0f, 0.0f, 1.0f, COL_LEFT },
        { 128.0f, 128.0f, 0.0f, 1.0f, COL_LEFT },
        { 0.0f, 128.0f, 0.0f, 1.0f, COL_LEFT },
        { 128.0f, 0.0f, 0.0f, 1.0f, COL_RIGHT },
        { 256.0f, 0.0f, 0.0f, 1.0f, COL_RIGHT },
        { 256.0f, 128.0f, 0.0f, 1.0f, COL_RIGHT },
        { 128.0f, 128.0f, 0.0f, 1.0f, COL_RIGHT },
    };
    static const WORD indices[12] = {
        0,
        1,
        2,
        0,
        2,
        3, // left quad
        4,
        5,
        6,
        4,
        6,
        7, // right quad
    };

    D3DVertexBuffer* pVB = D3DDevice_CreateVertexBuffer2(sizeof(verts));
    xt_chk("d3d.vb_ok", 1, pVB != NULL);
    D3DIndexBuffer* pIB = D3DDevice_CreateIndexBuffer2(sizeof(indices));
    xt_chk("d3d.ib_ok", 1, pIB != NULL);
    if(pVB == NULL || pIB == NULL)
        xt_end_and_exit();

    BYTE* pVBData = NULL;
    hr = pVB->Lock(0, 0, &pVBData, 0);
    xt_chk("d3d.vb_lock_ok", 1, SUCCEEDED(hr) && pVBData != NULL);
    if(SUCCEEDED(hr) && pVBData != NULL)
    {
        memcpy(pVBData, verts, sizeof(verts));
        pVB->Unlock();
    }
    BYTE* pIBData = NULL;
    hr = pIB->Lock(0, 0, &pIBData, 0);
    xt_chk("d3d.ib_lock_ok", 1, SUCCEEDED(hr) && pIBData != NULL);
    if(SUCCEEDED(hr) && pIBData != NULL)
    {
        memcpy(pIBData, indices, sizeof(indices));
        pIB->Unlock();
    }

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetIndices(pIB, 0);

    // Draw 1: indices [0..5] from the buffer start (left quad).
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, NULL);
    // Draw 2: indices [6..11] via a 12-byte index offset (right quad).
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)12);

    // Draw 3: DrawIndexedVerticesUP, triangle list from user memory (yellow,
    // 256..384 x 0..128). The count is the number of indices.
    static const VERTEX upListVerts[4] = {
        { 256.0f, 0.0f, 0.0f, 1.0f, COL_UP_LIST },
        { 384.0f, 0.0f, 0.0f, 1.0f, COL_UP_LIST },
        { 384.0f, 128.0f, 0.0f, 1.0f, COL_UP_LIST },
        { 256.0f, 128.0f, 0.0f, 1.0f, COL_UP_LIST },
    };
    static const WORD upListIndices[6] = { 0, 1, 2, 0, 2, 3 };
    D3DDevice_DrawIndexedVerticesUP(D3DPT_TRIANGLELIST, 6, upListIndices,
                                    upListVerts, sizeof(VERTEX));

    // Draw 4: DrawIndexedVerticesUP, quad list (magenta, 384..512 x 0..128);
    // each quad's four indices expand to two triangles.
    static const VERTEX upQuadVerts[4] = {
        { 384.0f, 0.0f, 0.0f, 1.0f, COL_UP_QUAD },
        { 512.0f, 0.0f, 0.0f, 1.0f, COL_UP_QUAD },
        { 512.0f, 128.0f, 0.0f, 1.0f, COL_UP_QUAD },
        { 384.0f, 128.0f, 0.0f, 1.0f, COL_UP_QUAD },
    };
    static const WORD upQuadIndices[4] = { 0, 1, 2, 3 };
    D3DDevice_DrawIndexedVerticesUP(D3DPT_QUADLIST, 4, upQuadIndices,
                                    upQuadVerts, sizeof(VERTEX));

    // Draw 5: DrawIndexedVerticesUP under a custom vertex shader (cyan quad,
    // 0..128 x 160..288). The shader reads v0 as clip-space position and v1
    // as diffuse colour -- the same bytes as VERTEX -- and its rcc keeps the
    // draw on the CPU vertex-shader path.
    static const VERTEX upVshVerts[4] = {
        { -1.0f, 0.33333f, 0.0f, 1.0f, COL_UP_VSH },
        { -0.6f, 0.33333f, 0.0f, 1.0f, COL_UP_VSH },
        { -0.6f, -0.2f, 0.0f, 1.0f, COL_UP_VSH },
        { -1.0f, -0.2f, 0.0f, 1.0f, COL_UP_VSH },
    };
    static const WORD upVshIndices[6] = { 0, 1, 2, 0, 2, 3 };
    const DWORD declaration[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(0, D3DVSDT_FLOAT4),
        D3DVSD_REG(1, D3DVSDT_D3DCOLOR),
        D3DVSD_END()
    };
    DWORD vertexShader = 0;
    hr = D3DDevice_CreateVertexShader(declaration, g_CpuBridgeShader,
                                      &vertexShader, 0);
    xt_chk("d3d.vsh_ok", 1, SUCCEEDED(hr) && vertexShader != 0);
    if(SUCCEEDED(hr) && vertexShader != 0)
    {
        D3DDevice_SetVertexShader(vertexShader);
        D3DDevice_DrawIndexedVerticesUP(D3DPT_TRIANGLELIST, 6, upVshIndices,
                                        upVshVerts, sizeof(VERTEX));
        D3DDevice_SetVertexShader(FVF_VERTEX);
    }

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
            xt_chk_u32("d3d.idx_left_red", COL_LEFT & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 64, 64));
            xt_chk_u32("d3d.idx_right_green", COL_RIGHT & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 192, 64));
            xt_chk_u32("d3d.idx_up_list_yellow", COL_UP_LIST & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 64));
            xt_chk_u32("d3d.idx_up_quad_magenta", COL_UP_QUAD & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 448, 64));
            xt_chk_u32("d3d.idx_up_vsh_cyan", COL_UP_VSH & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 64, 224));
            xt_chk_u32("d3d.idx_clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 480, 400));
        }
    }

    xt_end_and_exit();
}
