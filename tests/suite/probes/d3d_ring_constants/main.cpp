// d3d_ring_constants -- verifies VSH constant uploads written inline into
// the native push ring via BeginState/EndState reach CPU vertex shaders.
#include "xdk_xtrace.h"
#include "cpu_bridge.h"

struct Vertex
{
    float x, y, z;
};

static DWORD read_pixel(void* bits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)bits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_ring_constants");

    const int upload = xt_is_hle_patched((const void*)D3DDevice_LoadVertexShaderProgram);
    const int select = xt_is_hle_patched((const void*)D3DDevice_SelectVertexShader);
    xt_chk("ring.upload_hle", 1, upload);
    xt_chk("ring.select_hle", 1, select);
    if(!upload || !select)
    {
        xt_end_and_exit();
    }

    D3DDevice_LoadVertexShaderProgram(g_CpuBridgeShader, 12);
    D3DVERTEXATTRIBUTEFORMAT vaf;
    ZeroMemory(&vaf, sizeof(vaf));
    vaf.Input[0].StreamIndex = 0;
    vaf.Input[0].Offset = 0;
    vaf.Input[0].Format = D3DVSDT_FLOAT3;
    D3DDevice_SelectVertexShaderDirect(&vaf, 12);

    // Poison c4..c8 with a degenerate zero matrix and blue color first.
    const float zeroMatrix[16] = {};
    const float blue[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    D3DDevice_SetVertexShaderConstant(4, zeroMatrix, 4);
    D3DDevice_SetVertexShaderConstant(8, blue, 1);

    // Push identity rows for c4..c7 and red (1,0,0,1) for c8 through inline
    // BeginState/EndState packets in the native push ring (load slot 96+4=100).
    DWORD* push = D3DDevice_BeginState(23);
    xt_chk("ring.begin_state_ok", 1, push != NULL);
    if(push == NULL)
    {
        xt_end_and_exit();
    }
    push[0] = 0x00041EA4u; // SET_TRANSFORM_CONSTANT_LOAD, count = 1
    push[1] = 100u;        // hardware slot for c4 (c4 -> 4 + 96)
    push[2] = (20u << 18) | 0x0B80u; // SET_TRANSFORM_CONSTANT, 20 dwords = 5 vectors
    const float payload[20] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
        1.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(push + 3, payload, sizeof(payload));
    D3DDevice_EndState(push + 23);

    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, 0xFF0000FF, 1.0f, 0);
    const Vertex triangle[] = {
        { -0.6f, -0.6f, 0.5f },
        { 0.6f, -0.6f, 0.5f },
        { -0.6f, 0.6f, 0.5f },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, triangle, sizeof(Vertex));
    D3DDevice_BlockUntilIdle();

    D3DSurface* backBuffer = D3DDevice_GetBackBuffer2(0);
    xt_chk("ring.backbuffer_ok", 1, backBuffer != NULL);
    if(backBuffer != NULL)
    {
        D3DLOCKED_RECT locked;
        locked.pBits = NULL;
        D3DSurface_LockRect(backBuffer, &locked, NULL, D3DLOCK_READONLY);
        xt_chk("ring.lock_ok", 1, locked.pBits != NULL);
        if(locked.pBits != NULL)
        {
            xt_chk_u32("ring.red_from_ring_constants", 0x00FF0000,
                       read_pixel(locked.pBits, locked.Pitch, 200, 300));
            xt_chk_u32("ring.blue_outside", 0x000000FF,
                       read_pixel(locked.pBits, locked.Pitch, 550, 50));
        }
    }

    xt_end_and_exit();
}
