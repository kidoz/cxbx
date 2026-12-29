// d3d_registered_texture -- pixel-exact verification of the write paths that
// touch a REGISTERED texture: a resource built outside D3DDevice::Create* and
// handed to D3D through Register, the way title resource systems load their
// textures (XDK xbresource.h: Register(base) over one contiguous block).
//
// Under the native Vulkan backend Register captures the texels guest-direct
// into a byte container and leaves the host texture an empty shell. A later
// un-modeled write drops that container and the bind pull falls back to the
// host texture, so the captured bytes must be laid into the shell BEFORE the
// write lands: baking afterwards reverts the write; not baking at all leaves
// everything the write did not touch black (Turok Evolution's frontend).
//
// A registered LINEAR texture (D3DFMT_LIN_*) keeps its guest block as a live
// source: every bind rebuilds the texture from it, because titles stream new
// frames straight into that memory. On Xbox the texture's level 0 IS that
// memory, so every write path must reach the block -- a write that lands
// only in a host copy is discarded by the next bind.
//
// Ten registered 64x64 textures, each written in its top-right quadrant
// unless noted:
//   A  DXT1, CopyRects from a DXT1 image surface      (host-forward copy)
//   B  swizzled A8R8G8B8, CopyRects from a render target (native readback)
//   C  DXT1, writable full LockRect through the level surface
//      -- the path Turok Evolution's frontend textures take.
//   D  linear, CopyRects from an image surface; its bottom-left quadrant is
//      then streamed straight into the registered block
//   E  linear, CopyRects from a render target
//   F  linear, writable full LockRect through the level surface
//   G  linear, writable sub-rect LockRect through the texture
//   H  linear, quadrant streamed straight into the registered block, no D3D
//      write at all (control: the block is the live source)
//   I  swizzled A8, top-left quadrant at half opacity, transparent elsewhere
//   J  swizzled A8R8G8B8, repeated full texture locks in Morton order
// Every quad maps the whole texture, so one screen quadrant shows one
// texture quadrant.
//
// Readback discipline (see d3d_clear_present): all rendering first, one
// backbuffer LockRect at the very end, no Present afterward.
#include "xdk_xtrace.h"
#include <xgraphics.h>

#define TEX_SIZE 64
#define TEX_HALF (TEX_SIZE / 2)
// The texture object is 20 bytes and Data must sit on a D3DTEXTURE_ALIGNMENT
// (128-byte) boundary, so the texels start at the first one.
#define TEXEL_OFFSET 128

// 3x3 grid of 144x144 quads.
#define QUAD           144
#define QUAD_X(column) (52.0f + (column) * 204.0f)
#define QUAD_Y(row)    (12.0f + (row) * 156.0f)

static const D3DCOLOR COL_CLEAR = 0xFF202020; // dark grey

static const D3DCOLOR COL_A_BASE = 0xFFFF0000;   // red    -> blue by the image copy
static const D3DCOLOR COL_A_COPY = 0xFF0000FF;   // blue
static const D3DCOLOR COL_B_BASE = 0xFFFFFFFF;   // white  -> green by the target copy
static const D3DCOLOR COL_B_COPY = 0xFF00FF00;   // green
static const D3DCOLOR COL_C_BASE = 0xFF00FFFF;   // cyan   -> magenta by the lock
static const D3DCOLOR COL_C_LOCK = 0xFFFF00FF;   // magenta
static const D3DCOLOR COL_D_BASE = 0xFFFF8000;   // orange -> violet by the image copy
static const D3DCOLOR COL_D_COPY = 0xFF8000FF;   // violet
static const D3DCOLOR COL_D_STREAM = 0xFF000080; // dark blue, streamed into the block
static const D3DCOLOR COL_E_BASE = 0xFFFFFF80;   // yellow -> teal by the target copy
static const D3DCOLOR COL_E_COPY = 0xFF008080;   // teal
static const D3DCOLOR COL_F_BASE = 0xFF80FF80;   // light green -> purple by the lock
static const D3DCOLOR COL_F_LOCK = 0xFF800080;   // purple
static const D3DCOLOR COL_G_BASE = 0xFF8080FF;   // light blue -> salmon by the sub-rect lock
static const D3DCOLOR COL_G_LOCK = 0xFFFF8080;   // salmon
static const D3DCOLOR COL_H_BASE = 0xFF80FFFF;   // light cyan -> light grey, streamed
static const D3DCOLOR COL_H_STREAM = 0xFFC0C0C0; // light grey

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1)

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

// One solid-colour DXT1 block. c0 above c1 selects the four-colour mode and
// index 0 returns c0, so every texel decodes to the exact RGB565 colour.
static void put_dxt1_block(BYTE* block, D3DCOLOR color)
{
    // RGB565: the top 5 bits of red, 6 of green and 5 of blue.
    const WORD c0 = (WORD)((((color >> 19) & 0x1F) << 11) |
                           (((color >> 10) & 0x3F) << 5) |
                           ((color >> 3) & 0x1F));
    *(WORD*)(block + 0) = c0;
    *(WORD*)(block + 2) = 0;
    *(DWORD*)(block + 4) = 0;
}

// Fills one quadrant of a 32-bit 64x64 body (row pitch TEX_SIZE texels).
static void fill_quadrant(DWORD* body, int left, int top, D3DCOLOR color)
{
    for(int y = top; y < top + TEX_HALF; ++y)
    {
        for(int x = left; x < left + TEX_HALF; ++x)
            body[y * TEX_SIZE + x] = color;
    }
}

// Builds and registers a texture the way a resource system does: one
// contiguous block holding the object and its texels, the header's Data an
// offset into that block, then Register(base). dxt selects a DXT1 body of
// solid blocks. Other bodies hold A8 or 32-bit texels. ppBlock, when
// given, receives the block so the caller can stream into it.
static D3DTexture* register_texture(D3DFORMAT format, D3DCOLOR base, bool dxt,
                                    BYTE** ppBlock = NULL, bool withMip = false)
{
    const UINT pitch = dxt ? (TEX_SIZE / 4) * 8 : TEX_SIZE * (format == D3DFMT_A8 ? 1 : 4);
    const DWORD levelBytes = pitch * (dxt ? TEX_SIZE / 4 : TEX_SIZE);
    const DWORD bytes = TEXEL_OFFSET + levelBytes + (withMip ? levelBytes / 4 : 0);
    BYTE* block = (BYTE*)D3D_AllocContiguousMemory(bytes, D3DTEXTURE_ALIGNMENT);
    if(ppBlock != NULL)
        *ppBlock = block;
    if(block == NULL)
        return NULL;
    D3DTexture* texture = (D3DTexture*)block;
    ZeroMemory(texture, sizeof(*texture));
    XGSetTextureHeader(TEX_SIZE, TEX_SIZE, withMip ? 2 : 1, 0, format, D3DPOOL_DEFAULT,
                       texture, TEXEL_OFFSET, pitch);
    BYTE* body = block + TEXEL_OFFSET;
    if(dxt)
    {
        for(int i = 0; i < (TEX_SIZE / 4) * (TEX_SIZE / 4); ++i)
            put_dxt1_block(body + i * 8, base);
    }
    else if(format == D3DFMT_A8)
    {
        // The top-left quadrant comes first in Morton order.
        ZeroMemory(body, TEX_SIZE * TEX_SIZE);
        memset(body, 0x80, TEX_HALF * TEX_HALF);
    }
    else
    {
        // Swizzled bodies are written in Morton order; a solid colour is
        // invariant under it.
        for(int i = 0; i < TEX_SIZE * TEX_SIZE; ++i)
            ((DWORD*)body)[i] = base;
    }
    if(withMip)
    {
        for(DWORD offset = 0; offset < levelBytes / 4; offset += dxt ? 8 : 4)
        {
            if(dxt)
                put_dxt1_block(body + levelBytes + offset, COL_B_COPY);
            else
                *(DWORD*)(body + levelBytes + offset) = COL_A_COPY;
        }
    }
    D3DTexture_Register(texture, block);
    return texture;
}

// A QUAD x QUAD screen quad at (x, y) mapping the whole texture; the
// diffuse white leaves the texture colour unchanged under the default
// stage-0 MODULATE.
static void draw_quad(float x, float y, D3DTexture* texture, float s = (float)QUAD)
{
    const VERTEX tris[6] = {
        { x, y, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f },
        { x + s, y, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f },
        { x, y + s, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f },
        { x + s, y, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f },
        { x + s, y + s, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 1.0f },
        { x, y + s, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f },
    };
    D3DDevice_SetTexture(0, texture);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, tris, sizeof(VERTEX));
}

// Pixel at the centre of a texture quadrant on the quad in grid cell
// (column, row). dx selects the quad's left (0) or right (1) half, dy its
// top (0) or bottom (1) half. Centres sit 36 px from every boundary, so the
// sample never lands on a filtering seam.
static DWORD quad_pixel(void* pBits, INT pitch, int column, int row, int dx, int dy)
{
    const int x = (int)QUAD_X(column) + 36 + dx * 72;
    const int y = (int)QUAD_Y(row) + 36 + dy * 72;
    return read_pixel(pBits, pitch, x, y);
}

void __cdecl main()
{
    xt_begin("d3d_registered_texture");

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

    // -- The registered textures ---------------------------------------------
    BYTE* pBlockD = NULL;
    BYTE* pBlockH = NULL;
    D3DTexture* pTexA = register_texture(D3DFMT_DXT1, COL_A_BASE, true);
    // A caller-owned header can outlive its host texture. Release it before
    // registering another texture, then use A again through GetSurfaceLevel.
    if(pTexA != NULL)
    {
        D3DResource_Release((D3DResource*)pTexA);
        xt_chk("reg.released_lock", 1, pTexA->Lock == 0);
    }
    D3DTexture* pTexB = register_texture(D3DFMT_A8R8G8B8, COL_B_BASE, false);
    D3DTexture* pTexC = register_texture(D3DFMT_DXT1, COL_C_BASE, true);
    D3DTexture* pTexD = register_texture(D3DFMT_LIN_A8R8G8B8, COL_D_BASE, false, &pBlockD);
    D3DTexture* pTexE = register_texture(D3DFMT_LIN_A8R8G8B8, COL_E_BASE, false);
    D3DTexture* pTexF = register_texture(D3DFMT_LIN_A8R8G8B8, COL_F_BASE, false);
    D3DTexture* pTexG = register_texture(D3DFMT_LIN_A8R8G8B8, COL_G_BASE, false);
    D3DTexture* pTexH = register_texture(D3DFMT_LIN_A8R8G8B8, COL_H_BASE, false, &pBlockH);
    D3DTexture* pTexI = register_texture(D3DFMT_A8, 0, false);
    D3DTexture* pTexJ = register_texture(D3DFMT_A8R8G8B8, COL_A_BASE, false);
    xt_chk("reg.textures_ok", 1,
           pTexA != NULL && pTexB != NULL && pTexC != NULL && pTexD != NULL &&
               pTexE != NULL && pTexF != NULL && pTexG != NULL && pTexH != NULL &&
               pTexI != NULL && pTexJ != NULL && pBlockD != NULL && pBlockH != NULL);
    if(pTexA == NULL || pTexB == NULL || pTexC == NULL || pTexD == NULL ||
       pTexE == NULL || pTexF == NULL || pTexG == NULL || pTexH == NULL ||
       pTexI == NULL || pTexJ == NULL || pBlockD == NULL || pBlockH == NULL)
        xt_end_and_exit();

    // Register resolves Data once. A later bind or header reuse must not
    // treat the original file offset as an absolute guest address.
    xt_chk("reg.resolved_data", 1,
           pTexA->Data == (DWORD)((BYTE*)pTexA + TEXEL_OFFSET) &&
               pTexB->Data == (DWORD)((BYTE*)pTexB + TEXEL_OFFSET) &&
               pTexD->Data == (DWORD)(pBlockD + TEXEL_OFFSET));

    D3DSurface* pLevelA = D3DTexture_GetSurfaceLevel2(pTexA, 0);
    D3DSurface* pLevelB = D3DTexture_GetSurfaceLevel2(pTexB, 0);
    D3DSurface* pLevelC = D3DTexture_GetSurfaceLevel2(pTexC, 0);
    D3DSurface* pLevelD = D3DTexture_GetSurfaceLevel2(pTexD, 0);
    D3DSurface* pLevelE = D3DTexture_GetSurfaceLevel2(pTexE, 0);
    D3DSurface* pLevelF = D3DTexture_GetSurfaceLevel2(pTexF, 0);
    xt_chk("reg.levels_ok", 1,
           pLevelA != NULL && pLevelB != NULL && pLevelC != NULL &&
               pLevelD != NULL && pLevelE != NULL && pLevelF != NULL);
    if(pLevelA == NULL || pLevelB == NULL || pLevelC == NULL ||
       pLevelD == NULL || pLevelE == NULL || pLevelF == NULL)
        xt_end_and_exit();

    RECT src = { 0, 0, TEX_HALF, TEX_HALF };
    POINT dst = { TEX_HALF, 0 }; // -> the texture's top-right quadrant

    // -- A: CopyRects from a DXT1 image surface -------------------------------
    D3DSurface* pDxtImage = NULL;
    D3DDevice_CreateImageSurface(TEX_HALF, TEX_HALF, D3DFMT_DXT1, &pDxtImage);
    xt_chk("reg.dxt_image_ok", 1, pDxtImage != NULL);
    if(pDxtImage != NULL)
    {
        D3DLOCKED_RECT ilr;
        ilr.pBits = NULL;
        D3DSurface_LockRect(pDxtImage, &ilr, NULL, 0);
        xt_chk("reg.dxt_image_lock_ok", 1, ilr.pBits != NULL);
        if(ilr.pBits != NULL)
        {
            for(int y = 0; y < TEX_HALF / 4; ++y)
            {
                BYTE* row = (BYTE*)ilr.pBits + y * ilr.Pitch;
                for(int x = 0; x < TEX_HALF / 4; ++x)
                    put_dxt1_block(row + x * 8, COL_A_COPY);
            }
        }
        D3DDevice_CopyRects(pDxtImage, &src, 1, pLevelA, &dst);
    }

    // -- D: CopyRects from a linear image surface, then a streamed write ------
    D3DSurface* pLinImage = NULL;
    D3DDevice_CreateImageSurface(TEX_HALF, TEX_HALF, D3DFMT_LIN_A8R8G8B8,
                                 &pLinImage);
    xt_chk("reg.lin_image_ok", 1, pLinImage != NULL);
    if(pLinImage != NULL)
    {
        D3DLOCKED_RECT ilr;
        ilr.pBits = NULL;
        D3DSurface_LockRect(pLinImage, &ilr, NULL, 0);
        xt_chk("reg.lin_image_lock_ok", 1, ilr.pBits != NULL);
        if(ilr.pBits != NULL)
        {
            for(int y = 0; y < TEX_HALF; ++y)
            {
                DWORD* row = (DWORD*)((BYTE*)ilr.pBits + y * ilr.Pitch);
                for(int x = 0; x < TEX_HALF; ++x)
                    row[x] = COL_D_COPY;
            }
        }
        D3DDevice_CopyRects(pLinImage, &src, 1, pLevelD, &dst);

        // The title now streams into its own registered memory, as it would
        // per frame: another quadrant, straight into the block.
        fill_quadrant((DWORD*)(pBlockD + TEXEL_OFFSET), 0, TEX_HALF,
                      COL_D_STREAM);
    }

    // -- B, E: CopyRects from a render target ----------------------------------
    D3DSurface* pOriginalRT = D3DDevice_GetRenderTarget2();
    D3DTexture* pTarget = D3DDevice_CreateTexture2(
        TEX_SIZE, TEX_SIZE, 1, 1, D3DUSAGE_RENDERTARGET,
        D3DFMT_LIN_A8R8G8B8, D3DRTYPE_TEXTURE);
    D3DSurface* pTargetSurf = pTarget ? D3DTexture_GetSurfaceLevel2(pTarget, 0)
                                      : NULL;
    xt_chk("reg.target_ok", 1,
           pOriginalRT != NULL && pTarget != NULL && pTargetSurf != NULL);
    if(pOriginalRT != NULL && pTarget != NULL && pTargetSurf != NULL)
    {
        D3DVIEWPORT8 vpRT = { 0, 0, TEX_SIZE, TEX_SIZE, 0.0f, 1.0f };
        D3DVIEWPORT8 vpBB = { 0, 0, 640, 480, 0.0f, 1.0f };

        // B: the swizzled texture takes the target's green.
        D3DDevice_SetRenderTarget(pTargetSurf, NULL);
        D3DDevice_SetViewport(&vpRT);
        D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_B_COPY, 1.0f, 0);
        D3DDevice_SetRenderTarget(pOriginalRT, NULL);
        D3DDevice_SetViewport(&vpBB);
        D3DDevice_CopyRects(pTargetSurf, &src, 1, pLevelB, &dst);

        // E: the linear texture takes the target's teal.
        D3DDevice_SetRenderTarget(pTargetSurf, NULL);
        D3DDevice_SetViewport(&vpRT);
        D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_E_COPY, 1.0f, 0);
        D3DDevice_SetRenderTarget(pOriginalRT, NULL);
        D3DDevice_SetViewport(&vpBB);
        D3DDevice_CopyRects(pTargetSurf, &src, 1, pLevelE, &dst);
    }

    // -- C, F: writable full lock through the level surface --------------------
    D3DLOCKED_RECT clr;
    clr.pBits = NULL;
    D3DSurface_LockRect(pLevelC, &clr, NULL, 0);
    xt_chk("reg.c_lock_ok", 1, clr.pBits != NULL);
    if(clr.pBits != NULL)
    {
        // Rewrite only the top-right quadrant's blocks: the rest of the
        // level must keep the registered texels.
        for(int y = 0; y < TEX_HALF / 4; ++y)
        {
            BYTE* row = (BYTE*)clr.pBits + y * clr.Pitch;
            for(int x = TEX_HALF / 4; x < TEX_SIZE / 4; ++x)
                put_dxt1_block(row + x * 8, COL_C_LOCK);
        }
    }

    D3DLOCKED_RECT flr;
    flr.pBits = NULL;
    D3DSurface_LockRect(pLevelF, &flr, NULL, 0);
    xt_chk("reg.f_lock_ok", 1, flr.pBits != NULL);
    if(flr.pBits != NULL)
    {
        for(int y = 0; y < TEX_HALF; ++y)
        {
            DWORD* row = (DWORD*)((BYTE*)flr.pBits + y * flr.Pitch);
            for(int x = TEX_HALF; x < TEX_SIZE; ++x)
                row[x] = COL_F_LOCK;
        }
    }

    // -- G: writable sub-rect lock through the texture -------------------------
    RECT corner = { TEX_HALF, 0, TEX_SIZE, TEX_HALF };
    D3DLOCKED_RECT glr;
    glr.pBits = NULL;
    D3DTexture_LockRect(pTexG, 0, &glr, &corner, 0);
    xt_chk("reg.g_lock_ok", 1, glr.pBits != NULL);
    if(glr.pBits != NULL)
    {
        // A sub-rect lock starts at the rect's first texel.
        for(int y = 0; y < TEX_HALF; ++y)
        {
            DWORD* row = (DWORD*)((BYTE*)glr.pBits + y * glr.Pitch);
            for(int x = 0; x < TEX_HALF; ++x)
                row[x] = COL_G_LOCK;
        }
    }

    // -- H: streamed straight into the registered block, no D3D write ----------
    fill_quadrant((DWORD*)(pBlockH + TEXEL_OFFSET), TEX_HALF, 0, COL_H_STREAM);

    // -- Draw -------------------------------------------------------------------
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    draw_quad(QUAD_X(0), QUAD_Y(0), pTexA);
    draw_quad(QUAD_X(1), QUAD_Y(0), pTexB);
    draw_quad(QUAD_X(2), QUAD_Y(0), pTexC);
    draw_quad(QUAD_X(0), QUAD_Y(1), pTexD);
    draw_quad(QUAD_X(1), QUAD_Y(1), pTexE);
    draw_quad(QUAD_X(2), QUAD_Y(1), pTexF);
    draw_quad(QUAD_X(0), QUAD_Y(2), pTexG);
    draw_quad(QUAD_X(1), QUAD_Y(2), pTexH);

    // In Morton order the second quarter is the top right. In row order
    // it would be a horizontal band. Re-lock after sampling the first frame.
    for(int frame = 0; frame < 2; ++frame)
    {
        D3DLOCKED_RECT lock = { 0 };
        D3DTexture_LockRect(pTexJ, 0, &lock, NULL, 0);
        if(lock.pBits == NULL)
        {
            xt_chk("reg.j_lock", 1, 0);
            xt_end_and_exit();
        }
        DWORD* quadrant = (DWORD*)lock.pBits + TEX_HALF * TEX_HALF;
        for(int i = 0; i < TEX_HALF * TEX_HALF; ++i)
            quadrant[i] = frame == 0 ? COL_A_COPY : COL_B_COPY;
        draw_quad(8, 104.0f + 48.0f * frame, pTexJ, 32);
    }

    // Blend white by the sampled alpha. The zero-alpha texels leave the clear intact.
    D3DDevice_SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    D3DDevice_SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    D3DDevice_SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    D3DDevice_SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    draw_quad(QUAD_X(2), QUAD_Y(2), pTexI);
    // Keep texture alpha while selecting diffuse RGB. The second draw begins
    // halfway down the cell so its covered quadrant occupies the bottom left.
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    draw_quad(QUAD_X(2), QUAD_Y(2) + QUAD / 2, pTexI);

    // In the left margin, combine B's green quadrant with white diffuse and
    // an asymmetric RGB factor to distinguish all three arguments.
    D3DDevice_SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
    D3DDevice_SetRenderState_TextureFactor(0xFF4080C0);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG0, D3DTA_TFACTOR);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MULTIPLYADD);
    draw_quad(8, 8, pTexB, 32);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_LERP);
    draw_quad(8, 56, pTexB, 32);

    // A red 64x64 base and a distinct 32x32 mip. Sampling at half size
    // must use the guest-supplied colour, including for compressed blocks.
    D3DTexture* dxtMip = register_texture(D3DFMT_DXT1, COL_A_BASE, true, NULL, true);
    D3DTexture* argbMip = register_texture(D3DFMT_A8R8G8B8, COL_A_BASE, false, NULL, true);
    xt_chk("reg.mips_created", 1, dxtMip && argbMip);
    if(!dxtMip || !argbMip)
        xt_end_and_exit();
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_POINT);
    draw_quad(8, 208, dxtMip, 32);
    draw_quad(8, 256, argbMip, 32);
    D3DDevice_SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTEXF_NONE);
    draw_quad(8, 304, argbMip, 32);

    // -- Single readback at the end ----------------------------------------------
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
            xt_chk_u32("reg.dxt_mip", 0x00FF00, read_pixel(lr.pBits, lr.Pitch, 24, 224));
            xt_chk_u32("reg.argb_mip", 0x0000FF, read_pixel(lr.pBits, lr.Pitch, 24, 272));
            xt_chk_u32("reg.mips_off", 0xFF0000, read_pixel(lr.pBits, lr.Pitch, 24, 320));
            xt_chk_u32("reg.multiply_add", 0x40FFC0, read_pixel(lr.pBits, lr.Pitch, 32, 16));
            xt_chk_u32("reg.lerp", 0xBFFF3F, read_pixel(lr.pBits, lr.Pitch, 32, 64));
            xt_chk_u32("reg.j_first", COL_A_COPY & 0xFFFFFF, read_pixel(lr.pBits, lr.Pitch, 32, 108));
            xt_chk_u32("reg.j_second", COL_B_COPY & 0xFFFFFF, read_pixel(lr.pBits, lr.Pitch, 32, 156));
            xt_chk_u32("reg.j_untouched", COL_A_BASE & 0xFFFFFF, read_pixel(lr.pBits, lr.Pitch, 16, 164));
            // Written quadrant, then an untouched one, per texture.
            xt_chk_u32("reg.a_copy_quadrant", COL_A_COPY & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 0, 1, 0));
            xt_chk_u32("reg.a_untouched", COL_A_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 0, 0, 1));

            xt_chk_u32("reg.b_copy_quadrant", COL_B_COPY & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 0, 1, 0));
            xt_chk_u32("reg.b_untouched", COL_B_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 0, 0, 1));

            xt_chk_u32("reg.c_lock_quadrant", COL_C_LOCK & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 0, 1, 0));
            xt_chk_u32("reg.c_untouched", COL_C_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 0, 0, 1));

            // D: the copy, the later streamed write and the never-touched
            // quadrant must all show.
            xt_chk_u32("reg.d_copy_quadrant", COL_D_COPY & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 1, 1, 0));
            xt_chk_u32("reg.d_streamed_quadrant", COL_D_STREAM & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 1, 0, 1));
            xt_chk_u32("reg.d_untouched", COL_D_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 1, 0, 0));

            xt_chk_u32("reg.e_copy_quadrant", COL_E_COPY & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 1, 1, 0));
            xt_chk_u32("reg.e_untouched", COL_E_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 1, 0, 1));

            xt_chk_u32("reg.f_lock_quadrant", COL_F_LOCK & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 1, 1, 0));
            xt_chk_u32("reg.f_untouched", COL_F_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 1, 0, 1));

            xt_chk_u32("reg.g_lock_rect", COL_G_LOCK & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 2, 1, 0));
            xt_chk_u32("reg.g_untouched", COL_G_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 0, 2, 0, 1));

            xt_chk_u32("reg.h_streamed_quadrant", COL_H_STREAM & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 2, 1, 0));
            xt_chk_u32("reg.h_untouched", COL_H_BASE & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 1, 2, 0, 1));

            // 128/255 white over 0x20 grey rounds to 0x90.
            xt_chk_u32("reg.i_alpha", 0x909090,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 2, 0, 0));
            xt_chk_u32("reg.i_diffuse_texture_alpha", 0x909090,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 2, 0, 1));
            xt_chk_u32("d3d.px_clear", COL_CLEAR & 0xFFFFFF,
                       quad_pixel(lr.pBits, lr.Pitch, 2, 2, 1, 1));
        }
    }

    xt_end_and_exit();
}
