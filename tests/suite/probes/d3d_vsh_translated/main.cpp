// d3d_vsh_translated -- a vertex shader the vs.1.1 translation can express
// must still draw. The emulator-owned device has no vertex-program stage, so
// such a program runs on the CPU executor; until it was routed there, every
// draw under it fell into the fixed-function branch and was refused with
// "requires XYZRHW (fvf=0x00000000)" (Arx Fatalis draws its world geometry
// that way).
//
// The program maps v0 by c0..c3 into clip space and passes the diffuse
// colour through. With M = diag(0.25, 0.25, 0, 1) a vertex at (x, y) lands on
// screen pixel (320 + 80x, 240 - 60y) on the 640x480 backbuffer.
//
// Layout drawn onto a blue clear:
//   240..400 x 180..300   two triangles through a REGISTERED vertex buffer
//                          and index buffer (how title resource systems hand
//                          D3D their geometry): the lower-left half red and
//                          the upper-right half green, the second drawn
//                          through a 6-byte index-buffer offset. Samples sit
//                          just inside the left and right edges and just
//                          outside the top and bottom edges, so a viewport
//                          scale that ignored the aspect ratio shows.
//   40..160 x 360..420    white triangle straight from user memory
//                          (DrawVerticesUP)
//   480..600 x 360..420   red triangle from a nonzero first vertex
//   480..600 x 45..105    green triangle after editing that same range
//   40..160 x 45..105     green triangle using a direct index pointer
//   everything else         stays blue (untouched clear)
//
// Readback discipline: all drawing happens before the single readback at the
// end (see d3d_clear_present).
#include "xdk_xtrace.h"
#include "cpu_bridge.h"
#include "state_shader.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF; // blue
static const D3DCOLOR COL_LOWER = 0xFFFF0000; // red
static const D3DCOLOR COL_UPPER = 0xFF00FF00; // green
static const D3DCOLOR COL_UP = 0xFFFFFFFF;    // white

struct VERTEX
{
    float x, y, z;
    D3DCOLOR color;
};

// Each registered buffer is one contiguous block: the object, then its data.
#define VB_DATA_OFFSET 128
#define IB_DATA_OFFSET 128

static const VERTEX VERTICES[9] = {
    // Lower-left triangle: (240,300), (400,300), (240,180). Red.
    { -1.0f, -1.0f, 0.0f, COL_LOWER },
    { 1.0f, -1.0f, 0.0f, COL_LOWER },
    { -1.0f, 1.0f, 0.0f, COL_LOWER },
    // Upper-right triangle: (400,300), (400,180), (240,180). Green.
    { 1.0f, -1.0f, 0.0f, COL_UPPER },
    { 1.0f, 1.0f, 0.0f, COL_UPPER },
    { -1.0f, 1.0f, 0.0f, COL_UPPER },
    { 2.0f, -2.0f, 0.0f, COL_LOWER },
    { 2.0f, -3.0f, 0.0f, COL_LOWER },
    { 3.5f, -3.0f, 0.0f, COL_LOWER },
};

static const WORD INDICES[6] = { 0, 1, 2, 3, 4, 5 };

// (40,360), (40,420), (160,420): the right angle sits at (40,420).
static const VERTEX UP_VERTICES[3] = {
    { -3.5f, -2.0f, 0.0f, COL_UP },
    { -3.5f, -3.0f, 0.0f, COL_UP },
    { -2.0f, -3.0f, 0.0f, COL_UP },
};

// Row-vector clip = v * M: x and y scaled by a quarter, w untouched.
static const float CLIP_SCALE[4][4] = {
    { 0.25f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.25f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 0.0f },
    { 0.0f, 0.0f, 0.0f, 1.0f },
};

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_vsh_translated");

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

    // Register the geometry the way a resource system does: one contiguous
    // block per buffer holding the object and its data, the header's Data an
    // offset into that block, then Register(base).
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
    XGSetVertexBufferHeader(sizeof(VERTICES), 0, 0, D3DPOOL_DEFAULT,
                            pVB, VB_DATA_OFFSET);
    D3DVertexBuffer_Register(pVB, vbBlock);
    // Register rewrites Data from the block offset to the backing address.
    xt_chk("d3d.vb_register_ok", 1, pVB->Data != 0);

    IDirect3DIndexBuffer8* pIB = (IDirect3DIndexBuffer8*)ibBlock;
    XGSetIndexBufferHeader(sizeof(INDICES), 0, D3DFMT_INDEX16,
                           D3DPOOL_DEFAULT, pIB, IB_DATA_OFFSET);
    D3DIndexBuffer_Register(pIB, ibBlock);
    xt_chk("d3d.ib_register_ok", 1, pIB->Data != 0);
    if(pVB->Data == 0 || pIB->Data == 0)
        xt_end_and_exit();

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShaderConstant(0, CLIP_SCALE, 4);
    D3DDevice_SetVertexShader(vertexShader);

    // Registered stream 0 and indices [0..2] from the index-buffer start,
    // then indices [3..5] through a 6-byte offset.
    D3DDevice_SetStreamSource(0, pVB, sizeof(VERTEX));
    D3DDevice_SetIndices(pIB, 0);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 3, NULL);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 3, (CONST WORD*)6);

    // A second draw must observe new bytes at the same address without
    // registering or rebinding the stream again.
    D3DDevice_DrawVertices(D3DPT_TRIANGLELIST, 6, 3);
    D3DDevice_BlockUntilIdle();
    VERTEX* live = (VERTEX*)(vbBlock + VB_DATA_OFFSET);
    for(UINT i = 6; i < 9; ++i)
    {
        live[i].y += 5.25f;
        live[i].color = COL_UPPER;
    }
    D3DDevice_DrawVertices(D3DPT_TRIANGLELIST, 6, 3);

    // Unbinding the index buffer switches the argument from offset to pointer.
    D3DDevice_BlockUntilIdle();
    for(UINT j = 6; j < 9; ++j)
        live[j].x -= 5.5f;
    const WORD directIndices[] = { 6, 7, 8 };
    D3DDevice_SetIndices(NULL, 0);
    D3DDevice_DrawIndexedVertices(D3DPT_TRIANGLELIST, 3, directIndices);

    // Switch away, then load and select the program for the white UP triangle.
    D3DDevice_SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    DWORD stateShader = 0;
    hr = D3DDevice_CreateVertexShader(NULL, g_StateShader, &stateShader, 0);
    xt_chk("vsh.state_created", 1, SUCCEEDED(hr) && stateShader != 0);
    if(FAILED(hr) || !stateShader)
        xt_end_and_exit();
    UINT slots = 0;
    D3DDevice_GetVertexShaderSize(vertexShader, &slots);
    xt_chk_u32("vsh.instruction_count", g_CpuBridgeShader[0] >> 16, slots);
    D3DDevice_LoadVertexShader(vertexShader, 0);
    D3DDevice_LoadVertexShader(stateShader, slots);
    const float zero[4] = { 0, 0, 0, 0 };
    D3DDevice_SetVertexShaderConstant(0, zero, 1);
    D3DDevice_SelectVertexShader(stateShader, slots);
    D3DDevice_RunVertexStateShader(slots, CLIP_SCALE[0]);
    D3DDevice_SelectVertexShader(vertexShader, 0);

    // The white triangle uses a declaration with no attached program.
    // Upload the instructions separately at a nonzero starting slot.
    DWORD layout = 0;
    hr = D3DDevice_CreateVertexShader(declaration, NULL, &layout, 0);
    xt_chk("vsh.layout", 1, SUCCEEDED(hr) && layout != 0);
    const int upload = xt_is_hle_patched((const void*)D3DDevice_LoadVertexShaderProgram);
    xt_chk("vsh.program_upload", 1, upload);
    if(upload && layout)
    {
        D3DDevice_LoadVertexShaderProgram(g_CpuBridgeShader, 12);
        D3DDevice_SelectVertexShader(layout, 12);
    }
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, UP_VERTICES,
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
            xt_chk_u32("vsh.lower_left_red", COL_LOWER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 280, 280));
            xt_chk_u32("vsh.upper_right_green", COL_UPPER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 360, 200));
            // Ten pixels inside the side edges: a narrower viewport scale
            // leaves them blue.
            xt_chk_u32("vsh.left_edge_red", COL_LOWER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 250, 240));
            xt_chk_u32("vsh.right_edge_green", COL_UPPER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 390, 240));
            // Just outside the top and bottom edges: a square that ignored
            // the 4:3 aspect ratio (80 pixels per unit in y as in x) would
            // cover them.
            xt_chk_u32("vsh.clear_above_square", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 390, 172));
            xt_chk_u32("vsh.clear_below_square", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 250, 310));
            xt_chk_u32("vsh.offset_red", COL_LOWER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 510, 405));
            xt_chk_u32("vsh.live_green", COL_UPPER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 510, 90));
            xt_chk_u32("vsh.direct_green", COL_UPPER & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 70, 90));
            xt_chk_u32("vsh.up_white", COL_UP & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 70, 405));
            xt_chk_u32("vsh.clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 520, 120));
        }
    }

    xt_end_and_exit();
}
