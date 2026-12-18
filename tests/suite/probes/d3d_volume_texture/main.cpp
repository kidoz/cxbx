// d3d_volume_texture -- pixel-exact verification of REGISTERED volume
// textures under the native Vulkan backend. An Xbox volume texture carries
// the plain TEXTURE resource type; only its Format word counts a third
// dimension. Register used to take the flat 2D path for it regardless:
// depth ignored, every slice sampling slice 0, and a swizzled volume's
// unswizzle walking depth*height rows into a one-slice container.
//
// Three registered volumes, built the way a title resource system loads
// them (XGSetVolumeTextureHeader over one contiguous block, texels at a
// D3DTEXTURE_ALIGNMENT offset, then D3DVolumeTexture_Register):
//   S  D3DFMT_A8R8G8B8 32x32x4, body in the XDK Swizzler's 3D order
//   A  D3DFMT_A8R8G8B8 64x32x8, the same with unequal axes (different
//      Morton bit counts per axis)
//   L  D3DFMT_LIN_A8R8G8B8 32x32, Depth 4 requested -- the control: the
//      XDK header setter stores the depth for swizzled and compressed
//      layouts only; a linear header keeps none (PSIZE 0), which the XDK's
//      own GetSize reads back as one slice, so every depth samples slice 0.
// Every texel's colour encodes its own (x, y, z), so a sample that lands on
// the wrong axis fails. Each slice is sampled at point-filtered texel
// centres through a 3-float FVF texcoord set, plus an untouched control.
//
// Readback discipline (see d3d_clear_present): all rendering first, one
// backbuffer LockRect at the very end, no Present afterward.
#include "xdk_xtrace.h"
#include <xgraphics.h>

// The texture object is 20 bytes and Data must sit on a D3DTEXTURE_ALIGNMENT
// (128-byte) boundary, so the texels start at the first one.
#define TEXEL_OFFSET 128

// One grid row per 4-deep volume (both sample positions side by side); the
// 8-deep one takes two rows, one per sample position.
#define MAX_SLICES     8
#define QUAD_W         68
#define QUAD_H         96
#define QUAD_X(column) (16.0f + (column) * 76.0f)
#define QUAD_Y(row)    (10.0f + (row) * 106.0f)

static const D3DCOLOR COL_CLEAR = 0xFF202020; // dark grey

struct VOLUME
{
    const char* name;
    D3DFORMAT format;
    bool swizzled;
    int width;
    int height;
    int depth;
    int row; // grid row of its first sample position
};

static const VOLUME VOLUMES[3] = {
    { "linear", D3DFMT_LIN_A8R8G8B8, false, 32, 32, 4, 0 },
    { "swizzled", D3DFMT_A8R8G8B8, true, 32, 32, 4, 1 },
    { "asymmetric", D3DFMT_A8R8G8B8, true, 64, 32, 8, 2 },
};

struct VERTEX
{
    float x, y, z, rhw;
    D3DCOLOR color;
    float u, v, w;
};
#define FVF_VERTEX (D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1 | \
                    D3DFVF_TEXCOORDSIZE3(0))

static DWORD read_pixel(void* pBits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)pBits + y * pitch + x * 4)) & 0x00FFFFFF;
}

// Red carries the slice, green the column, blue the row.
static D3DCOLOR texel(int x, int y, int z)
{
    return D3DCOLOR_ARGB(0xFF, 0x18 + 0x1F * z, x * 4, y * 8);
}

// Builds and registers a volume the way a resource system does: one
// contiguous block holding the object and its texels, the header's Data an
// offset into that block, then Register(base). A swizzled body is written in
// the XDK Swizzler's 3D order; a linear one slice by slice.
static D3DVolumeTexture* register_volume(const VOLUME& volume)
{
    const DWORD pitch = volume.width * 4;
    const DWORD bytes = TEXEL_OFFSET + pitch * volume.height * volume.depth;
    BYTE* block = (BYTE*)D3D_AllocContiguousMemory(bytes, D3DTEXTURE_ALIGNMENT);
    if(block == NULL)
        return NULL;
    D3DVolumeTexture* texture = (D3DVolumeTexture*)block;
    ZeroMemory(texture, sizeof(*texture));
    XGSetVolumeTextureHeader(volume.width, volume.height, volume.depth, 1, 0,
                             volume.format, D3DPOOL_DEFAULT, texture,
                             TEXEL_OFFSET, volume.swizzled ? 0 : pitch);
    DWORD* body = (DWORD*)(block + TEXEL_OFFSET);
    Swizzler swizzler(volume.width, volume.height, volume.depth);
    for(int z = 0; z < volume.depth; ++z)
    {
        for(int y = 0; y < volume.height; ++y)
        {
            for(int x = 0; x < volume.width; ++x)
            {
                const DWORD index =
                    volume.swizzled
                        ? swizzler.Swizzle(x, y, z)
                        : (DWORD)(z * volume.width * volume.height +
                                  y * volume.width + x);
                body[index] = texel(x, y, z);
            }
        }
    }
    D3DVolumeTexture_Register(texture, block);
    return texture;
}

// A QUAD_W x QUAD_H screen quad at (x, y) whose every vertex carries the
// same texcoord: under point sampling the whole quad shows that one texel.
// The diffuse white leaves the texture colour unchanged under the default
// stage-0 MODULATE.
static void draw_texel_quad(float x, float y, int tx, int ty, int tz,
                            const VOLUME& volume)
{
    const float u = (tx + 0.5f) / volume.width;
    const float v = (ty + 0.5f) / volume.height;
    const float w = (tz + 0.5f) / volume.depth;
    const VERTEX tris[6] = {
        { x, y, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
        { x + QUAD_W, y, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
        { x, y + QUAD_H, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
        { x + QUAD_W, y, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
        { x + QUAD_W, y + QUAD_H, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
        { x, y + QUAD_H, 0.0f, 1.0f, 0xFFFFFFFF, u, v, w },
    };
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, tris, sizeof(VERTEX));
}

// Grid cell (column, row) of sample position s of slice tz. A 4-deep volume
// shares its row between both sample positions (slices left, the same
// slices again right); the 8-deep one needs all eight columns per sample
// position and takes the row below for the second.
static void grid_cell(const VOLUME& volume, int tz, int s, int& column,
                      int& row)
{
    if(volume.depth * 2 <= MAX_SLICES)
    {
        column = tz + s * volume.depth;
        row = volume.row;
    }
    else
    {
        column = tz;
        row = volume.row + s;
    }
}

// (x, y) sample position s inside the volume, at a texel centre.
static void sample_xy(const VOLUME& volume, int s, int& x, int& y)
{
    x = s == 0 ? 5 : volume.width - 6;
    y = s == 0 ? 9 : volume.height - 2;
}

void __cdecl main()
{
    xt_begin("d3d_volume_texture");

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

    // -- The registered volumes ---------------------------------------------
    D3DVolumeTexture* volumes[3];
    BOOL volumesOk = TRUE;
    for(int i = 0; i < 3; ++i)
    {
        volumes[i] = register_volume(VOLUMES[i]);
        volumesOk = volumesOk && volumes[i] != NULL;
    }
    xt_chk("reg.volumes_ok", 1, volumesOk);
    if(!volumesOk)
        xt_end_and_exit();

    // The official header: a volume keeps the TEXTURE resource type and
    // counts three dimensions; the swizzled ones carry log2 of their depth
    // (4 -> 2, 8 -> 3), the linear one none.
    xt_chk_u32("reg.resource_type", D3DCOMMON_TYPE_TEXTURE,
               volumes[1]->Common & D3DCOMMON_TYPE_MASK);
    for(int i = 0; i < 3; ++i)
    {
        int depthLog2 = 0;
        while((1 << depthLog2) < VOLUMES[i].depth)
            ++depthLog2;

        char name[64];
        _snprintf(name, sizeof(name) - 1, "reg.%s_dimensions", VOLUMES[i].name);
        name[sizeof(name) - 1] = 0;
        xt_chk_u32(name, 3,
                   (volumes[i]->Format & D3DFORMAT_DIMENSION_MASK) >>
                       D3DFORMAT_DIMENSION_SHIFT);

        _snprintf(name, sizeof(name) - 1, "reg.%s_depth_log2", VOLUMES[i].name);
        name[sizeof(name) - 1] = 0;
        xt_chk_u32(name, VOLUMES[i].swizzled ? depthLog2 : 0,
                   (volumes[i]->Format & D3DFORMAT_PSIZE_MASK) >>
                       D3DFORMAT_PSIZE_SHIFT);
    }

    // -- Draw -----------------------------------------------------------------
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetVertexShader(FVF_VERTEX);
    D3DDevice_SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    D3DDevice_SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    D3DDevice_SetTextureStageState(0, D3DTSS_ADDRESSW, D3DTADDRESS_CLAMP);
    D3DDevice_SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    D3DDevice_SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);

    for(int i = 0; i < 3; ++i)
    {
        const VOLUME& volume = VOLUMES[i];
        D3DDevice_SetTexture(0, volumes[i]);
        for(int tz = 0; tz < volume.depth; ++tz)
        {
            for(int s = 0; s < 2; ++s)
            {
                int column, row, tx, ty;
                grid_cell(volume, tz, s, column, row);
                sample_xy(volume, s, tx, ty);
                draw_texel_quad(QUAD_X(column), QUAD_Y(row), tx, ty, tz,
                                volume);
            }
        }
    }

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
            for(int i = 0; i < 3; ++i)
            {
                const VOLUME& volume = VOLUMES[i];
                for(int tz = 0; tz < volume.depth; ++tz)
                {
                    for(int s = 0; s < 2; ++s)
                    {
                        int column, row, tx, ty;
                        grid_cell(volume, tz, s, column, row);
                        sample_xy(volume, s, tx, ty);
                        // The linear header is one slice deep: every
                        // requested depth shows slice 0.
                        const int shown = volume.swizzled ? tz : 0;
                        const D3DCOLOR expect = texel(tx, ty, shown);
                        const int x = (int)QUAD_X(column) + QUAD_W / 2;
                        const int y = (int)QUAD_Y(row) + QUAD_H / 2;

                        char name[64];
                        _snprintf(name, sizeof(name) - 1, "reg.%s_slice%d_sample%d",
                                  volume.name, tz, s);
                        name[sizeof(name) - 1] = 0;
                        xt_chk_u32(name, expect & 0xFFFFFF,
                                   read_pixel(lr.pBits, lr.Pitch, x, y));
                    }
                }
            }

            // The band below the grid was never drawn.
            xt_chk_u32("d3d.px_clear", COL_CLEAR & 0xFFFFFF,
                       read_pixel(lr.pBits, lr.Pitch, 328, 452));
        }
    }

    xt_end_and_exit();
}
