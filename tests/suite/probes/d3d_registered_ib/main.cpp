// d3d_registered_ib -- pixel-exact verification that a REGISTERED index
// buffer draws the indices it holds at draw time. Register hands D3D the
// buffer's backing store (the way title resource systems hand D3D their
// geometry); the title may fill the buffer afterwards, or reuse it for other
// indices, and the draw must see what is there when it is issued. An
// emulator that drew from a copy taken at Register would keep drawing the
// registration-time indices.
//
// The registered vertex buffer holds three 128x128 quads (pretransformed
// XYZRHW): red at x 0..128, green at x 128..256, yellow at x 256..384.
//
// Layout onto a blue clear, in draw order:
//   1. after Register the index data holds the red quad twice; the probe
//      rewrites it to [red quad, green quad] and draws 6 indices from the
//      start, then 6 more through a 12-byte index offset
//   2. the probe rewrites the first six indices to the yellow quad and
//      draws them
//   everything else stays blue (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_YELLOW = 0xFFFFFF00;

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

// Each registered buffer is one contiguous block: the object, then its data.
#define VB_DATA_OFFSET 128
#define IB_DATA_OFFSET 128

static const VERTEX VERTICES[12] = {
    { 0.0f, 0.0f, 0.0f, 1.0f, COL_RED },     // 0
    { 128.0f, 0.0f, 0.0f, 1.0f, COL_RED },   // 1
    { 128.0f, 128.0f, 0.0f, 1.0f, COL_RED }, // 2
    { 0.0f, 128.0f, 0.0f, 1.0f, COL_RED },   // 3
    { 128.0f, 0.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 0.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 128.0f, 0.0f, 1.0f, COL_GREEN },
    { 128.0f, 128.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 0.0f, 0.0f, 1.0f, COL_YELLOW },
    { 384.0f, 0.0f, 0.0f, 1.0f, COL_YELLOW },
    { 384.0f, 128.0f, 0.0f, 1.0f, COL_YELLOW },
    { 256.0f, 128.0f, 0.0f, 1.0f, COL_YELLOW },
};

static const WORD INDICES_AT_REGISTER[12] = {
    0,
    1,
    2,
    0,
    2,
    3, // red quad
    0,
    1,
    2,
    0,
    2,
    3, // the red quad again
};

static const WORD INDICES_FILLED[12] = {
    0,
    1,
    2,
    0,
    2,
    3, // red quad
    4,
    5,
    6,
    4,
    6,
    7, // green quad
};

static const WORD INDICES_REFILLED[6] = {
    8,
    9,
    10,
    8,
    10,
    11, // yellow quad
};

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_registered_ib");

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
    const UINT ibBytes = IB_DATA_OFFSET + sizeof(INDICES_AT_REGISTER);
    BYTE* ibBlock = (BYTE*)D3D_AllocContiguousMemory(ibBytes,
                                                     D3DTEXTURE_ALIGNMENT);
    xt_chk("d3d.blocks_ok", 1, vbBlock != NULL && ibBlock != NULL);
    if(vbBlock == NULL || ibBlock == NULL)
        xt_end_and_exit();

    ZeroMemory(vbBlock, VB_DATA_OFFSET);
    CopyMemory(vbBlock + VB_DATA_OFFSET, VERTICES, sizeof(VERTICES));
    IDirect3DVertexBuffer8* pVB = (IDirect3DVertexBuffer8*)vbBlock;
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_VERTEX, D3DPOOL_DEFAULT,
                            pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, vbBlock);

    // The index buffer is registered while it still holds the red quad twice.
    ZeroMemory(ibBlock, IB_DATA_OFFSET);
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_AT_REGISTER,
               sizeof(INDICES_AT_REGISTER));
    IDirect3DIndexBuffer8* pIB = (IDirect3DIndexBuffer8*)ibBlock;
    XGSetIndexBufferHeader(sizeof(INDICES_AT_REGISTER), 0, D3DFMT_INDEX16,
                           D3DPOOL_DEFAULT, pIB, IB_DATA_OFFSET);
    D3DIndexBuffer_Register(pIB, ibBlock);
    // Register rewrites Data from the block offset to the backing address.
    xt_chk("d3d.register_ok", 1, pVB->Data != 0 && pIB->Data != 0);
    if(pVB->Data == 0 || pIB->Data == 0)
        xt_end_and_exit();

    // Filled after Register, straight into the block the title still owns.
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_FILLED, sizeof(INDICES_FILLED));

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetIndices(pIB, 0);

    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, NULL);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)12);

    // Reused for other indices.
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_REFILLED,
               sizeof(INDICES_REFILLED));
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, NULL);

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
            xt_chk_u32("ib.filled_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 64, 64));
            xt_chk_u32("ib.filled_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 192, 64));
            xt_chk_u32("ib.refilled_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 64));
            xt_chk_u32("ib.clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 480, 400));
        }
    }

    xt_end_and_exit();
}
