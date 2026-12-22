// d3d_tex_swizzle -- pins SWIZZLED-texture upload fidelity in the D3D8 HLE.
// Real titles upload pre-swizzled (Morton-order) texel data into
// swizzled-format textures (X_D3DFMT_A8R8G8B8 = 0x06); real hardware reads
// them swizzled. The HLE tracks swizzled-format textures created through
// CreateTexture2 and unswizzles a locked level's pending Morton-order write
// in place when the lock is flushed (EmuCommitSwizzledTexture), so the host
// samples the texels the title intended.
//
// Both interpretations are checked, expectations encoding CORRECT behavior:
//   swz.linear_read_*  expect=0  -- pixels match the linear (mis)interpretation
//   swz.unswizzled_*   expect=1  -- pixels match the CORRECT unswizzled value
// (Before the 2026-07-14 unswizzle fix both groups were inverted; if this
// probe regresses to linear reads, the write-through commit broke. For the
// 2x2-block corner texels linear and correct agree; sample points below are
// chosen where they differ.)
#include "xdk_xtrace.h"
#include <xgraphics.h>

extern "C" PVOID NTAPI MmAllocateContiguousMemory(ULONG bytes);
extern "C" VOID NTAPI MmFreeContiguousMemory(PVOID address);

static const D3DCOLOR COL_CLEAR = 0xFF202020;

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

// Morton/swizzle offset for a square texture: x bits go to even positions,
// y bits to odd positions (the NV2A texture swizzle).
static int swz(int x, int y)
{
    int off = 0;
    for(int b = 0; b < 3; b++)
    { // 8x8 -> 3 bits each
        off |= ((x >> b) & 1) << (2 * b);
        off |= ((y >> b) & 1) << (2 * b + 1);
    }
    return off;
}

// Distinct, position-encoding texel color.
static D3DCOLOR texel_color(int x, int y)
{
    return 0xFF000000 | ((DWORD)(0x20 + x * 0x1C) << 16) |
           ((DWORD)(0x20 + y * 0x1C) << 8) | 0x55;
}

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

static DWORD g_upload[64]; // what we wrote, in memory order

void __cdecl main()
{
    xt_begin("d3d_tex_swizzle");

    LPDIRECT3D8 pD3D = Direct3DCreate8(D3D_SDK_VERSION);
    xt_chk("d3d.object_ok", 1, pD3D != NULL);

    D3DPRESENT_PARAMETERS d3dpp;
    ZeroMemory(&d3dpp, sizeof(d3dpp));
    d3dpp.BackBufferWidth = 640;
    d3dpp.BackBufferHeight = 480;
    d3dpp.BackBufferFormat = D3DFMT_LIN_X8R8G8B8;
    d3dpp.BackBufferCount = 1;
    d3dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;

    D3DDevice* pDevice = NULL;
    HRESULT hr = pD3D->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                    D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                    &d3dpp, &pDevice);
    xt_chk("d3d.device_ok", 1, SUCCEEDED(hr) && pDevice != NULL);
    if(FAILED(hr) || pDevice == NULL)
        xt_end_and_exit();

    // SWIZZLED-format texture; upload the texels in Morton order, exactly as
    // a title with pre-swizzled assets does.
    D3DTexture* pTex = D3DDevice_CreateTexture2(8, 8, 1, 1, 0,
                                                D3DFMT_A8R8G8B8, // swizzled!
                                                D3DRTYPE_TEXTURE);
    xt_chk("d3d.tex_create_ok", 1, pTex != NULL);
    if(pTex == NULL)
        xt_end_and_exit();

    for(int y = 0; y < 8; y++)
        for(int x = 0; x < 8; x++)
            g_upload[swz(x, y)] = texel_color(x, y);

    // Match XG's output against independently interleaved addresses.
    DWORD linearPixels[64];
    DWORD swizzled[64];
    for(int i = 0; i < 64; ++i)
        linearPixels[i] = texel_color(i % 8, i / 8);
    memset(swizzled, 0, sizeof(swizzled));
    XGSwizzleRect(linearPixels, 0, NULL, swizzled, 8, 8, NULL, 4);
    xt_chk("swz.xg_full", 1, memcmp(swizzled, g_upload, sizeof(g_upload)) == 0);

    // Non-square destination, pitched source and an untouched control.
    RECT source = { 1, 2, 4, 4 };
    POINT dest = { 3, 1 };
    memset(swizzled, 0, sizeof(swizzled));
    XGSwizzleRect(linearPixels, 32, &source, swizzled, 8, 4, &dest, 4);
    xt_chk("swz.xg_rect", 1,
           swizzled[swz(3, 1)] == linearPixels[17] &&
               swizzled[swz(5, 2)] == linearPixels[27] &&
               swizzled[swz(2, 1)] == 0);

    // A P8 atlas upload through the CPU physical alias must also update
    // the contiguous storage the GPU reads. Check every byte, including
    // untouched texels outside the pitched subrectangle.
    BYTE* atlas = (BYTE*)MmAllocateContiguousMemory(4096);
    xt_chk("swz.atlas_alloc", 1, atlas != NULL);
    if(atlas != NULL)
    {
        BYTE indices[64];
        BYTE expected[64];
        for(int i = 0; i < 64; ++i)
            indices[i] = (BYTE)(i + 1);
        memset(atlas, 0xFF, 64);
        memset(expected, 0xFF, sizeof(expected));
        for(int y = 0; y < 2; ++y)
            for(int x = 0; x < 3; ++x)
                expected[swz(3 + x, 1 + y)] = indices[(2 + y) * 8 + 1 + x];
        BYTE* alias = (BYTE*)((DWORD)atlas | 0x80000000u);
        XGSwizzleRect(indices, 8, &source, alias, 8, 8, &dest, 1);
        xt_chk("swz.alias_rect", 1, memcmp(atlas, expected, sizeof(expected)) == 0);
        MmFreeContiguousMemory(atlas);
    }

    D3DLOCKED_RECT tlr;
    tlr.pBits = NULL;
    D3DTexture_LockRect(pTex, 0, &tlr, NULL, 0);
    xt_chk("d3d.tex_lock_ok", 1, tlr.pBits != NULL);
    if(tlr.pBits != NULL)
    {
        // A swizzled texture is one contiguous Morton-ordered block; write it
        // through the row pointers the host lock reports.
        for(int row = 0; row < 8; row++)
            memcpy((BYTE*)tlr.pBits + row * tlr.Pitch, &g_upload[row * 8], 8 * 4);
    }

    // Guest D3DX queries the surface returned from a texture before uploading.
    // The HLE must retain that child surface in its live host-resource set.
    D3DTexture* pSurfaceTex = D3DDevice_CreateTexture2(
        8, 8, 1, 1, 0, D3DFMT_A8R8G8B8, D3DRTYPE_TEXTURE);
    xt_chk("d3d.surface_tex_create_ok", 1, pSurfaceTex != NULL);

    D3DSurface* pSurface = NULL;
    if(pSurfaceTex != NULL)
    {
        pSurface = D3DTexture_GetSurfaceLevel2(pSurfaceTex, 0);
    }
    xt_chk("d3d.surface_level_ok", 1, pSurface != NULL);

    D3DSURFACE_DESC surfaceDesc;
    memset(&surfaceDesc, 0, sizeof(surfaceDesc));
    if(pSurface != NULL)
    {
        D3DSurface_GetDesc(pSurface, &surfaceDesc);
    }
    xt_chk_u32("d3d.surface_desc_width", 8, surfaceDesc.Width);
    xt_chk_u32("d3d.surface_desc_height", 8, surfaceDesc.Height);

    // A non-square chain reaches one row before the final level. Check
    // that writing the smallest mip does not overwrite its larger siblings.
    D3DTexture* chain = D3DDevice_CreateTexture2(
        8, 4, 1, 4, 0, D3DFMT_A8R8G8B8, D3DRTYPE_TEXTURE);
    xt_chk("swz.mip_create", 1, chain != NULL);
    if(chain != NULL)
    {
        for(DWORD level = 0; level < 4; ++level)
        {
            D3DSurface* mip = D3DTexture_GetSurfaceLevel2(chain, level);
            D3DSURFACE_DESC desc;
            memset(&desc, 0, sizeof(desc));
            if(mip != NULL)
            {
                D3DSurface_GetDesc(mip, &desc);
            }
            xt_chk("swz.mip_extent", 1,
                   desc.Width == (8u >> level) && desc.Height == (level < 2 ? 4u >> level : 1u));
            D3DLOCKED_RECT write = { 0 };
            D3DTexture_LockRect(chain, level, &write, NULL, 0);
            xt_chk("swz.mip_write", 1, write.pBits != NULL);
            if(write.pBits != NULL)
            {
                *(DWORD*)write.pBits = 0xFF010200u + level;
            }
        }
        for(DWORD level = 0; level < 4; ++level)
        {
            D3DLOCKED_RECT read = { 0 };
            D3DTexture_LockRect(chain, level, &read, NULL, D3DLOCK_READONLY);
            xt_chk_u32("swz.mip_independent", 0xFF010200u + level,
                       read.pBits != NULL ? *(DWORD*)read.pBits : 0u);
        }
    }

    // A thumbnail conversion writes a tiled level, then reads the same
    // Morton data through the parent texture and through the level again.
    if(pSurface != NULL)
    {
        D3DLOCKED_RECT write = { 0 };
        D3DSurface_LockRect(pSurface, &write, NULL, D3DLOCK_TILED);
        xt_chk("swz.tiled_write", 1, write.pBits != NULL);
        if(write.pBits != NULL)
        {
            memcpy(write.pBits, g_upload, sizeof(g_upload));
            D3DLOCKED_RECT read = { 0 };
            D3DTexture_LockRect(pSurfaceTex, 0, &read, NULL, D3DLOCK_READONLY);
            xt_chk("swz.tiled_texture_read", 1,
                   read.pBits != NULL && memcmp(read.pBits, g_upload, sizeof(g_upload)) == 0);
            read.pBits = NULL;
            D3DSurface_LockRect(pSurface, &read, NULL, D3DLOCK_TILED | D3DLOCK_READONLY);
            xt_chk("swz.tiled_surface_read", 1,
                   read.pBits != NULL && memcmp(read.pBits, g_upload, sizeof(g_upload)) == 0);
        }
    }

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetTexture(0, pTex);
    D3DDevice_SetVertexShader(FVF_VERTEX);

    // 64x64 quad at (64,64): 8x point-filtered magnification.
    static const VERTEX tris[6] = {
        { 64.0f, 64.0f, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f },
        { 128.0f, 64.0f, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f },
        { 64.0f, 128.0f, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f },
        { 128.0f, 64.0f, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f },
        { 128.0f, 128.0f, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 1.0f },
        { 64.0f, 128.0f, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, tris, sizeof(VERTEX));

    D3DSurface* pBB = D3DDevice_GetBackBuffer2(0);
    xt_chk("d3d.backbuffer_ok", 1, pBB != NULL);
    if(pBB != NULL)
    {
        D3DSURFACE_DESC backDesc;
        memset(&backDesc, 0, sizeof(backDesc));
        D3DSurface_GetDesc(pBB, &backDesc);
        xt_chk_u32("swz.back_width", 640, backDesc.Width);
        xt_chk_u32("swz.back_height", 480, backDesc.Height);
        xt_chk_u32("swz.back_format", D3DFMT_LIN_X8R8G8B8, backDesc.Format);
        D3DLOCKED_RECT lr;
        lr.pBits = NULL;
        D3DSurface_LockRect(pBB, &lr, NULL, D3DLOCK_READONLY);
        xt_chk("d3d.lock_ok", 1, lr.pBits != NULL);
        if(lr.pBits != NULL)
        {
            // Texels where linear and unswizzled interpretations DIFFER.
            static const struct
            {
                int tx, ty;
            } samples[3] = { { 2, 1 }, { 5, 3 }, { 6, 6 } };
            for(int i = 0; i < 3; i++)
            {
                int tx = samples[i].tx, ty = samples[i].ty;
                // center of the 8x8-pixel block for texel (tx,ty)
                DWORD got = read_pixel(lr.pBits, lr.Pitch,
                                       64 + tx * 8 + 4, 64 + ty * 8 + 4);
                DWORD linear = g_upload[ty * 8 + tx] & 0xFFFFFF;
                DWORD correct = texel_color(tx, ty) & 0xFFFFFF;
                char name[64];
                _snprintf(name, sizeof(name) - 1, "swz.linear_read_%d%d", tx, ty);
                name[sizeof(name) - 1] = 0;
                xt_chk(name, 0, got == linear);
                _snprintf(name, sizeof(name) - 1, "swz.unswizzled_%d%d", tx, ty);
                name[sizeof(name) - 1] = 0;
                xt_chk(name, 1, got == correct);
            }
        }
    }

    xt_end_and_exit();
}
