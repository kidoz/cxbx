// d3d_draw_vb -- pixel-exact verification of D3DDevice_DrawVertices, the
// fixed-function vertex-buffer draw (a DrawVertices under an FVF; the shader
// path has its own coverage in d3d_vsh_texture). The stream comes from a
// REGISTERED vertex buffer -- one contiguous block holding the object and its
// vertices, XGSetVertexBufferHeader + Register, the way title resource
// systems hand D3D their geometry -- bound on stream 0 with SetStreamSource
// and drawn from a non-zero start vertex.
//
// Layout drawn onto a blue clear (all pretransformed XYZRHW):
//   left half  (0..320 x 0..480)   green   two triangles
//   top-right  (320..640 x 0..240) red     two triangles
//   bottom-right                   stays blue (untouched clear)
// Vertex 0 of the buffer is never drawn; a draw that ignored the start
// vertex would triangulate the buffer shifted by one and leave
// d3d.px_tri_upper blue.
//
// Readback discipline (see d3d_clear_present): all rendering first, one
// LockRect readback at the very end, no Present afterward.
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_TRI = 0xFF00FF00;   // green
static const D3DCOLOR COL_QUAD = 0xFFFF0000;  // red

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

// The vertices follow the object in the block.
#define VB_DATA_OFFSET 128
#define VB_FIRST_DRAWN 1

static const VERTEX VERTICES[13] = {
    { 0.0f, 0.0f, 0.0f, 1.0f, 0xFFFF00FF }, // never drawn
    // Left half, green: upper-left triangle, then lower-right triangle.
    { 0.0f, 0.0f, 0.0f, 1.0f, COL_TRI },
    { 320.0f, 0.0f, 0.0f, 1.0f, COL_TRI },
    { 0.0f, 480.0f, 0.0f, 1.0f, COL_TRI },
    { 320.0f, 0.0f, 0.0f, 1.0f, COL_TRI },
    { 320.0f, 480.0f, 0.0f, 1.0f, COL_TRI },
    { 0.0f, 480.0f, 0.0f, 1.0f, COL_TRI },
    // Top-right quarter, red.
    { 320.0f, 0.0f, 0.0f, 1.0f, COL_QUAD },
    { 640.0f, 0.0f, 0.0f, 1.0f, COL_QUAD },
    { 320.0f, 240.0f, 0.0f, 1.0f, COL_QUAD },
    { 640.0f, 0.0f, 0.0f, 1.0f, COL_QUAD },
    { 640.0f, 240.0f, 0.0f, 1.0f, COL_QUAD },
    { 320.0f, 240.0f, 0.0f, 1.0f, COL_QUAD },
};

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_draw_vb");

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

    // Build and register the vertex buffer the way a resource system does:
    // one contiguous block holding the object and its vertices, the
    // header's Data an offset into that block, then Register(base).
    const UINT blockBytes = VB_DATA_OFFSET + sizeof(VERTICES);
    BYTE* block = (BYTE*)D3D_AllocContiguousMemory(blockBytes,
                                                   D3DTEXTURE_ALIGNMENT);
    xt_chk("d3d.vb_block_ok", 1, block != NULL);
    if(block == NULL)
        xt_end_and_exit();
    ZeroMemory(block, VB_DATA_OFFSET);
    CopyMemory(block + VB_DATA_OFFSET, VERTICES, sizeof(VERTICES));

    IDirect3DVertexBuffer8* pVB = (IDirect3DVertexBuffer8*)block;
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_VERTEX, D3DPOOL_DEFAULT,
                            pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, block);
    // Register rewrites Data from the block offset to the absolute address
    // of the backing store.
    xt_chk("d3d.vb_register_ok", 1, pVB->Data != 0);
    if(pVB->Data == 0)
        xt_end_and_exit();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetVertexShader(FVF_VERTEX);

    D3DDevice_DrawVertices(D3DPT_TRIANGLELIST, VB_FIRST_DRAWN, 12);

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
            // Inside the upper-left triangle only: the shifted triangulation
            // of a draw that ignored the start vertex leaves it blue.
            xt_chk_u32("d3d.px_tri_upper", COL_TRI & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 10, 200));
            xt_chk_u32("d3d.px_tri_lower", COL_TRI & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 300, 440));
            xt_chk_u32("d3d.px_quad", COL_QUAD & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 400, 120));
            xt_chk_u32("d3d.px_clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 480, 360));
        }
    }

    xt_end_and_exit();
}
