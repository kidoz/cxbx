// d3d_registered_lock -- pixel-exact verification that a REGISTERED buffer
// is unified memory: its Data field names the buffer's backing store, Lock
// hands that memory out (XDK: Lock returns Data + offset; an index buffer's
// Lock is entirely inline), and the draw reads it. The title may fill the
// buffer after Register through either the lock or its own block pointer;
// both must reach the same bytes.
//
// Register here hands D3D empty buffers: vertices collapsed to one point,
// indices all zero. Everything drawn is written afterwards.
//
// Layout drawn onto a blue clear, in draw order:
//   0..128 x 0..128      red     vertices and indices written through Lock
//   128..256 x 0..128    green   the same locked memory, second index range
//   384..512 x 0..128    white   vertices and indices written through the
//                          title's own block pointers (drawn over the first
//                          index range, which no longer names the red quad)
//   everything else      stays blue (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)

// Each registered buffer is one contiguous block: the object, then its data.
#define VB_DATA_OFFSET 128
#define IB_DATA_OFFSET 128
#define QUAD_VERTICES  12

// Four 128x128 quads along the top edge.
static const VERTEX VERTICES[QUAD_VERTICES] = {
    { 0.0f, 0.0f, 0.0f, 1.0f, COL_RED },
    { 128.0f, 0.0f, 0.0f, 1.0f, COL_RED },
    { 128.0f, 128.0f, 0.0f, 1.0f, COL_RED },
    { 0.0f, 0.0f, 0.0f, 1.0f, COL_RED },
    { 128.0f, 128.0f, 0.0f, 1.0f, COL_RED },
    { 0.0f, 128.0f, 0.0f, 1.0f, COL_RED },
    { 128.0f, 0.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 0.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 128.0f, 0.0f, 1.0f, COL_GREEN },
    { 128.0f, 0.0f, 0.0f, 1.0f, COL_GREEN },
    { 256.0f, 128.0f, 0.0f, 1.0f, COL_GREEN },
    { 128.0f, 128.0f, 0.0f, 1.0f, COL_GREEN },
};

static const VERTEX WHITE_VERTICES[6] = {
    { 384.0f, 0.0f, 0.0f, 1.0f, COL_WHITE },
    { 512.0f, 0.0f, 0.0f, 1.0f, COL_WHITE },
    { 512.0f, 128.0f, 0.0f, 1.0f, COL_WHITE },
    { 384.0f, 0.0f, 0.0f, 1.0f, COL_WHITE },
    { 512.0f, 128.0f, 0.0f, 1.0f, COL_WHITE },
    { 384.0f, 128.0f, 0.0f, 1.0f, COL_WHITE },
};

// Red quad, green quad; then the white quad's indices over the red quad's.
static const WORD INDICES_LOCKED[QUAD_VERTICES] = {
    0,
    1,
    2,
    3,
    4,
    5,
    6,
    7,
    8,
    9,
    10,
    11,
};
static const WORD INDICES_BLOCK[6] = {
    12,
    13,
    14,
    15,
    16,
    17,
};

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_registered_lock");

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

    const UINT vbBytes = VB_DATA_OFFSET + sizeof(VERTICES) + sizeof(WHITE_VERTICES);
    BYTE* vbBlock = (BYTE*)D3D_AllocContiguousMemory(vbBytes,
                                                     D3DTEXTURE_ALIGNMENT);
    const UINT ibBytes = IB_DATA_OFFSET + sizeof(INDICES_LOCKED);
    BYTE* ibBlock = (BYTE*)D3D_AllocContiguousMemory(ibBytes,
                                                     D3DTEXTURE_ALIGNMENT);
    xt_chk("d3d.blocks_ok", 1, vbBlock != NULL && ibBlock != NULL);
    if(vbBlock == NULL || ibBlock == NULL)
        xt_end_and_exit();

    // Empty at Register: every vertex is one point, every index is zero.
    ZeroMemory(vbBlock, vbBytes);
    ZeroMemory(ibBlock, ibBytes);
    IDirect3DVertexBuffer8* pVB = (IDirect3DVertexBuffer8*)vbBlock;
    XGSetVertexBufferHeader(vbBytes - VB_DATA_OFFSET, 0, FVF_VERTEX,
                            D3DPOOL_DEFAULT, pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, vbBlock);
    IDirect3DIndexBuffer8* pIB = (IDirect3DIndexBuffer8*)ibBlock;
    XGSetIndexBufferHeader(ibBytes - IB_DATA_OFFSET, 0, D3DFMT_INDEX16,
                           D3DPOOL_DEFAULT, pIB, IB_DATA_OFFSET);
    D3DIndexBuffer_Register(pIB, ibBlock);
    xt_chk("d3d.register_ok", 1, pVB->Data != 0 && pIB->Data != 0);
    if(pVB->Data == 0 || pIB->Data == 0)
        xt_end_and_exit();

    // A header with absolute Data can be locked before its first bind.
    D3DVertexBuffer direct;
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_VERTEX, D3DPOOL_DEFAULT,
                            &direct, (DWORD)(vbBlock + VB_DATA_OFFSET));
    const int lockHook = xt_is_hle_patched((const void*)D3DVertexBuffer_Lock2);
    xt_chk("d3d.vb_lock_hook", 1, lockHook);
    if(lockHook)
    {
        BYTE* data = D3DVertexBuffer_Lock2(&direct, 0);
        xt_chk("d3d.vb_first_lock", 1, data == vbBlock + VB_DATA_OFFSET);
        direct.Unlock();
    }

    // Lock hands out the buffer's backing store: Data + offset, inside the
    // block the title registered.
    BYTE* vbLock = NULL;
    pVB->Lock(0, 0, &vbLock, 0);
    xt_chk("d3d.vb_lock_ok", 1, vbLock != NULL);
    xt_chk("d3d.vb_lock_is_block", 1, vbLock == vbBlock + VB_DATA_OFFSET);
    BYTE* ibLock = NULL;
    pIB->Lock(0, 0, &ibLock, 0);
    xt_chk("d3d.ib_lock_is_block", 1, ibLock == ibBlock + IB_DATA_OFFSET);
    if(vbLock == NULL || ibLock == NULL)
        xt_end_and_exit();

    // Both quads' vertices and indices through the locks.
    CopyMemory(vbLock, VERTICES, sizeof(VERTICES));
    CopyMemory(ibLock, INDICES_LOCKED, sizeof(INDICES_LOCKED));
    pVB->Unlock();
    pIB->Unlock();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetIndices(pIB, 0);

    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, NULL);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, (CONST WORD*)12);

    // The white quad goes in through the title's own block pointers.
    CopyMemory(vbBlock + VB_DATA_OFFSET + sizeof(VERTICES), WHITE_VERTICES,
               sizeof(WHITE_VERTICES));
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_BLOCK, sizeof(INDICES_BLOCK));
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, NULL);

    // Draw the same quad one row down with indices in ordinary memory.
    D3DDevice_BlockUntilIdle();
    VERTEX* white = (VERTEX*)(vbBlock + VB_DATA_OFFSET + sizeof(VERTICES));
    for(UINT i = 0; i < 6; ++i)
        white[i].y += 128.0f;
    D3DDevice_SetIndices(NULL, 0);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 6, INDICES_BLOCK);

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
            xt_chk_u32("lock.indexed_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 64, 64));
            xt_chk_u32("lock.indexed_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 192, 64));
            // The white quad's vertices were written last, through the
            // block, and its indices took over the first index range.
            xt_chk_u32("lock.block_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 448, 64));
            xt_chk_u32("lock.direct_white", COL_WHITE & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 448, 192));
            xt_chk_u32("lock.clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 576, 64));
        }
    }

    xt_end_and_exit();
}
