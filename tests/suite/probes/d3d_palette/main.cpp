// Check the source and destination of a CPU texture upload separately.
#include "xdk_xtrace.h"

// Retail palette locks can reach this internal resource wait. Unlike
// BlockOnFence, its stdcall interface consumes two stack words.
namespace D3D
{
void WINAPI BlockOnTime(DWORD time, DWORD flags);
}

static void check_wait_stack()
{
    DWORD before = 0;
    DWORD after = 0;
    __asm { mov before, esp }
    D3D::BlockOnTime(0, 2);
    __asm { mov after, esp }
    xt_chk("wait.stack_balanced", 1, before == after);
}

static void require_patch(const char* label, const void* entry)
{
    const int patched = xt_is_hle_patched(entry);
    xt_chk(label, 1, patched);
    if(!patched)
    {
        xt_end_and_exit();
    }
}

static void check_linear_lock()
{
    D3DTexture* source = D3DDevice_CreateTexture2(
        64, 32, 1, 1, 0, D3DFMT_LIN_R5G6B5, D3DRTYPE_TEXTURE);
    xt_chk("linear.created", 1, source != NULL);
    if(!source)
    {
        return;
    }
    D3DLOCKED_RECT first = { 0 };
    D3DTexture_LockRect(source, 0, &first, NULL, 0);
    xt_chk("linear.lock", 1, first.pBits != NULL);
    if(!first.pBits)
    {
        return;
    }
    // Xbox locks expose persistent memory. A present does not revoke it.
    ((WORD*)first.pBits)[5] = 0;
    D3DDevice_Swap(D3DSWAP_DEFAULT);
    ((WORD*)first.pBits)[5] = 0x07E0;
    D3DLOCKED_RECT next = { 0 };
    D3DTexture_LockRect(source, 0, &next, NULL, 0);
    xt_chk("linear.live_write", 1, next.pBits && ((WORD*)next.pBits)[5] == 0x07E0);
}

struct Vertex
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

static void draw(float x)
{
    const Vertex quad[] = {
        { x, 32, 0, 1, 0xFFFFFFFF, 0, 0 },
        { x + 64, 32, 0, 1, 0xFFFFFFFF, 1, 0 },
        { x, 96, 0, 1, 0xFFFFFFFF, 0, 1 },
        { x + 64, 96, 0, 1, 0xFFFFFFFF, 1, 1 },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLESTRIP, 4, quad, sizeof(Vertex));
}

void __cdecl main()
{
    xt_begin("d3d_palette");
    require_patch("hle.device", (const void*)Direct3D_CreateDevice);
    require_patch("hle.texture", (const void*)D3DDevice_CreateTexture2);
    require_patch("hle.lock", (const void*)D3DTexture_LockRect);
    require_patch("hle.swap", (const void*)D3DDevice_Swap);
    require_patch("hle.palette", (const void*)D3DDevice_CreatePalette2);
    require_patch("hle.colors", (const void*)D3DPalette_Lock2);
    require_patch("hle.wait", (const void*)D3D::BlockOnTime);
    require_patch("hle.set_palette", (const void*)D3DDevice_SetPalette);
    require_patch("hle.set_texture", (const void*)D3DDevice_SetTexture);
    require_patch("hle.fvf", (const void*)D3DDevice_SetVertexShader);
    require_patch("hle.cull", (const void*)D3DDevice_SetRenderState_CullMode);
    require_patch("hle.draw", (const void*)D3DDevice_DrawVerticesUP);
    require_patch("hle.back", (const void*)D3DDevice_GetBackBuffer2);
    require_patch("hle.read", (const void*)D3DSurface_LockRect);

    D3DPRESENT_PARAMETERS pp = { 0 };
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_LIN_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    D3DDevice* device = NULL;
    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    if(d3d)
    {
        d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING,
                          &pp, &device);
    }
    xt_chk("device.created", 1, device != NULL);
    if(!device)
    {
        xt_end_and_exit();
    }
    check_wait_stack();
    check_linear_lock();

    D3DTexture* texture = D3DDevice_CreateTexture2(8, 8, 1, 1, 0, D3DFMT_P8, D3DRTYPE_TEXTURE);
    D3DPalette* palette = D3DDevice_CreatePalette2(D3DPALETTE_256);
    xt_chk("p8.created", 1, texture && palette);
    if(!texture || !palette)
    {
        xt_end_and_exit();
    }
    D3DLOCKED_RECT lock = { 0 };
    D3DTexture_LockRect(texture, 0, &lock, NULL, 0);
    D3DCOLOR* colors = D3DPalette_Lock2(palette, 0);
    xt_chk("p8.locks", 1, lock.pBits && colors);
    if(!lock.pBits || !colors)
    {
        xt_end_and_exit();
    }
    // Texel (2,1) occupies Morton offset 6, linear offset 10.
    memset(lock.pBits, 0, 64);
    ((BYTE*)lock.pBits)[6] = 201;
    colors[0] = 0xFF000000;
    colors[201] = 0xFFFF0000;
    D3DDevice_SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetPalette(0, palette);
    D3DDevice_SetTexture(0, texture);
    draw(32);
    lock.pBits = NULL;
    D3DTexture_LockRect(texture, 0, &lock, NULL, 0);
    xt_chk("p8.relock", 1, lock.pBits && ((BYTE*)lock.pBits)[6] == 201);
    colors[201] = 0xFF00FF00;
    D3DDevice_SetPalette(0, palette);
    draw(128);

    // Both stages read the same indices. Only stage 1 should see blue.
    D3DPalette* second = D3DDevice_CreatePalette2(D3DPALETTE_256);
    D3DCOLOR* blue = second ? D3DPalette_Lock2(second, 0) : NULL;
    xt_chk("p8.second_palette", 1, blue != NULL);
    if(!blue)
    {
        xt_end_and_exit();
    }
    blue[0] = blue[201] = 0xFF0000FF;
    D3DDevice_SetPalette(1, second);
    D3DDevice_SetTexture(1, texture);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLORARG2, D3DTA_CURRENT);
    D3DDevice_SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_ADD);
    draw(224);

    D3DSurface* back = D3DDevice_GetBackBuffer2(0);
    D3DLOCKED_RECT read = { 0 };
    if(back)
    {
        D3DSurface_LockRect(back, &read, NULL, D3DLOCK_READONLY);
    }
    xt_chk("p8.read", 1, read.pBits != NULL);
    if(read.pBits)
    {
        const DWORD* row = (const DWORD*)((const BYTE*)read.pBits + 44 * read.Pitch);
        xt_chk_u32("p8.red", 0xFF0000, row[52] & 0xFFFFFF);
        xt_chk_u32("p8.green", 0x00FF00, row[148] & 0xFFFFFF);
        xt_chk_u32("p8.neighbor", 0, row[156] & 0xFFFFFF);
        xt_chk_u32("p8.independent_stages", 0x00FFFF, row[244] & 0xFFFFFF);
        xt_chk_u32("p8.second_only", 0x0000FF, row[252] & 0xFFFFFF);
    }
    xt_end_and_exit();
}
