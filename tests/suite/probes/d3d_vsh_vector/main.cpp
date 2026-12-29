// The XDK Ripple shader uses expp.y to extract a fraction. Check all four
// components of both partial-precision instructions in one draw.
#include "xdk_xtrace.h"
#include "cpu_bridge.h"

struct Vertex
{
    float x, y, z;
    float useExp, useLog;
};

static const Vertex vertices[] = {
    { -0.9f, -0.8f, 0.5f, 1, 0 },
    { -0.5f, 0.8f, 0.5f, 1, 0 },
    { -0.1f, -0.8f, 0.5f, 1, 0 },
    { 0.1f, -0.8f, 0.5f, 0, 1 },
    { 0.5f, 0.8f, 0.5f, 0, 1 },
    { 0.9f, -0.8f, 0.5f, 0, 1 },
};

static const float constants[][4] = {
    { -1.25f, -6.0f, 0, 0 },
    // floor(-1.25) = -2, fractional part = 0.75.
    { 0.25f, 0.75f, 0.42044821f, 1 },
    // abs(-6) = 2^2 * 1.5.
    { 2, 1.5f, 2.5849625f, 1 },
    // Only Z is approximate. The other components are exact binary fractions.
    { 0, 0, 0.0005f, 0 },
};

static DWORD pixel(const D3DLOCKED_RECT& lock, int x)
{
    const BYTE* row = (const BYTE*)lock.pBits + 240 * lock.Pitch;
    return ((const DWORD*)row)[x] & 0xFFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_vsh_vector");
    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = { 0 };
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    D3DDevice* device = NULL;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device);
    xt_chk("d3d.device", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || !device)
    {
        xt_end_and_exit();
        return;
    }

    const DWORD declaration[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(0, D3DVSDT_FLOAT3),
        D3DVSD_REG(1, D3DVSDT_FLOAT2),
        D3DVSD_END()
    };
    DWORD shader = 0;
    hr = D3DDevice_CreateVertexShader(declaration, g_CpuBridgeShader, &shader, 0);
    xt_chk("d3d.shader", 1, SUCCEEDED(hr) && shader != 0);
    if(FAILED(hr) || !shader)
    {
        xt_end_and_exit();
        return;
    }

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, 0xFF123456, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetRenderState_ZEnable(FALSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    D3DDevice_SetVertexShaderConstant(0, constants, 4);
    D3DDevice_SetVertexShader(shader);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, vertices, sizeof(Vertex));

    D3DSurface* back = D3DDevice_GetBackBuffer2(0);
    D3DLOCKED_RECT lock = { 0 };
    if(back)
    {
        D3DSurface_LockRect(back, &lock, NULL, D3DLOCK_READONLY);
    }
    xt_chk("d3d.readback", 1, lock.pBits != NULL);
    if(lock.pBits)
    {
        xt_chk_u32("vsh.expp", 0xFFFFFF, pixel(lock, 160));
        xt_chk_u32("vsh.logp", 0xFFFFFF, pixel(lock, 480));
        xt_chk_u32("vsh.clear", 0x123456, pixel(lock, 320));
    }
    xt_end_and_exit();
}
