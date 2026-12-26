#include "xdk_xtrace.h"
#include "cpu_bridge.h"

struct Vertex
{
    float x, y, z;
    D3DCOLOR color;
};

static DWORD read_pixel(void* bits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)bits + y * pitch + x * 4)) & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_vaf_select");

    const int upload = xt_is_hle_patched((const void*)D3DDevice_LoadVertexShaderProgram);
    const int select = xt_is_hle_patched((const void*)D3DDevice_SelectVertexShader);
    xt_chk("vaf.upload_hle", 1, upload);
    xt_chk("vaf.select_hle", 1, select);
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
    vaf.Input[1].StreamIndex = 0;
    vaf.Input[1].Offset = 12;
    vaf.Input[1].Format = D3DVSDT_D3DCOLOR;

    D3DDevice_SelectVertexShaderDirect(&vaf, 12);
    const float identity[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    D3DDevice_SetVertexShaderConstant(0, identity, 4);
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, 0xFF0000FF, 1.0f, 0);

    const D3DCOLOR red = 0xFFFF0000;
    const Vertex triangle[] = {
        { -0.8f, -0.8f, 0.5f, red },
        { 0.8f, -0.8f, 0.5f, red },
        { -0.8f, 0.8f, 0.5f, red },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 3, triangle, sizeof(Vertex));
    D3DDevice_BlockUntilIdle();

    D3DSurface* backBuffer = D3DDevice_GetBackBuffer2(0);
    xt_chk("vaf.backbuffer", 1, backBuffer != NULL);
    if(backBuffer != NULL)
    {
        D3DLOCKED_RECT locked;
        locked.pBits = NULL;
        D3DSurface_LockRect(backBuffer, &locked, NULL, D3DLOCK_READONLY);
        xt_chk("vaf.lock", 1, locked.pBits != NULL);
        if(locked.pBits != NULL)
        {
            xt_chk_u32("vaf.red_pixel", red & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 200, 350));
            D3DSurface_UnlockRect(backBuffer);
        }
    }

    xt_end_and_exit();
}
