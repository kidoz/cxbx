// d3d_registered_high -- pixel-exact verification that a REGISTERED buffer
// whose backing store lives above the NV2A's 28-bit address window still
// draws. Register adds the header's Data offset to the base and masks the
// result into that window (the GPU's name for the memory); a title's own
// arena places resource blocks anywhere in its address space, and Arx
// Fatalis registers index and vertex buffers at 0x18xxxxxx. The masked
// address names nothing on the host: the emulator must read the block
// where the title put it, and the buffer's Data must stay that block.
//
// The block is committed at a fixed address above the window. The
// registered vertex buffer holds three 128x128 quads (pretransformed
// XYZRHW): red at x 0..128, green at x 128..256, yellow at x 256..384.
//
// Layout onto a blue clear, in draw order:
//   1. after Register the index data is rewritten to [red quad, green quad]
//      through the title's block pointer; 6 indices are drawn from the
//      start, then 6 more through a 12-byte index offset
//   2. the first six indices are rewritten to the yellow quad through the
//      index buffer's Lock and drawn
//   everything else stays blue (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include <xgraphics.h>

// The kernel export the XDK headers leave undeclared (an NTSTATUS, which is
// a LONG: negative when the call is refused).
extern "C" LONG NTAPI NtAllocateVirtualMemory(PVOID* BaseAddress,
                                              ULONG ZeroBits,
                                              PULONG AllocationSize,
                                              ULONG AllocationType,
                                              ULONG AllocationProtect);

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

// One committed block holds both buffers: the objects, then their data.
#define BLOCK_ADDRESS  ((PVOID)0x18000000)
#define BLOCK_BYTES    0x10000
#define VB_DATA_OFFSET 128
#define IB_OFFSET      0x2000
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
    xt_begin("d3d_registered_high");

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

    // The title's arena: committed where the title wants it.
    BYTE* block = (BYTE*)BLOCK_ADDRESS;
    ULONG blockBytes = BLOCK_BYTES;
    LONG status = NtAllocateVirtualMemory((PVOID*)&block, 0, &blockBytes,
                                          MEM_COMMIT | MEM_RESERVE,
                                          PAGE_READWRITE);
    xt_chk("d3d.high_block_ok", 1,
           status >= 0 && block == (BYTE*)BLOCK_ADDRESS &&
               (DWORD)block >= 0x10000000);
    if(status < 0 || block != (BYTE*)BLOCK_ADDRESS)
        xt_end_and_exit();

    BYTE* vbBlock = block;
    BYTE* ibBlock = block + IB_OFFSET;
    ZeroMemory(vbBlock, VB_DATA_OFFSET);
    CopyMemory(vbBlock + VB_DATA_OFFSET, VERTICES, sizeof(VERTICES));
    ZeroMemory(ibBlock, IB_DATA_OFFSET);
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_AT_REGISTER,
               sizeof(INDICES_AT_REGISTER));

    IDirect3DVertexBuffer8* pVB = (IDirect3DVertexBuffer8*)vbBlock;
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, FVF_VERTEX, D3DPOOL_DEFAULT,
                            pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, vbBlock);
    IDirect3DIndexBuffer8* pIB = (IDirect3DIndexBuffer8*)ibBlock;
    XGSetIndexBufferHeader(sizeof(INDICES_AT_REGISTER), 0, D3DFMT_INDEX16,
                           D3DPOOL_DEFAULT, pIB, IB_DATA_OFFSET);
    D3DIndexBuffer_Register(pIB, ibBlock);
    // Data names each buffer's backing store in the title's block -- above
    // the 28-bit window, not the masked address.
    xt_chk("d3d.register_ok", 1,
           pVB->Data == (DWORD)(vbBlock + VB_DATA_OFFSET) &&
               pIB->Data == (DWORD)(ibBlock + IB_DATA_OFFSET));
    if(pVB->Data == 0 || pIB->Data == 0)
        xt_end_and_exit();

    // Filled after Register, straight into the block the title still owns.
    CopyMemory(ibBlock + IB_DATA_OFFSET, INDICES_FILLED, sizeof(INDICES_FILLED));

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

    // Reused for other indices, through the lock this time.
    BYTE* ibLock = NULL;
    pIB->Lock(0, 0, &ibLock, 0);
    xt_chk("d3d.ib_lock_ok", 1, ibLock == ibBlock + IB_DATA_OFFSET);
    if(ibLock == NULL)
        xt_end_and_exit();
    CopyMemory(ibLock, INDICES_REFILLED, sizeof(INDICES_REFILLED));
    pIB->Unlock();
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
            xt_chk_u32("high.filled_red", COL_RED & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 64, 64));
            xt_chk_u32("high.filled_green", COL_GREEN & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 192, 64));
            xt_chk_u32("high.refilled_yellow", COL_YELLOW & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 320, 64));
            xt_chk_u32("high.clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 480, 400));
        }
    }

    xt_end_and_exit();
}
