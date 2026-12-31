// Verifies that CXBX's CPU vertex-shader bridge preserves all four components
// of an Xbox texture output and keeps a successfully translated pixel shader.
#include "xdk_xtrace.h"
#include "cpu_bridge.h"
#include <xgraphics.h>

static const D3DCOLOR COL_CLEAR = 0xFF0000FF;
static const D3DCOLOR COL_RED = 0xFFFF0000;
static const D3DCOLOR COL_GREEN = 0xFF00FF00;
static const D3DCOLOR COL_BLUE = 0xFF0000FF;
static const D3DCOLOR COL_WHITE = 0xFFFFFFFF;

struct VERTEX
{
    float position[4];
    D3DCOLOR color;
    float texCoord[4];
};

static DWORD read_pixel(void* bits, INT pitch, int x, int y)
{
    return (*(DWORD*)((BYTE*)bits + y * pitch + x * 4)) & 0x00FFFFFF;
}

static void fill_texture(D3DTexture* texture)
{
    D3DLOCKED_RECT locked;
    locked.pBits = NULL;
    D3DTexture_LockRect(texture, 0, &locked, NULL, 0);
    xt_chk("texture.lock_ok", 1, locked.pBits != NULL);
    if(locked.pBits == NULL)
        return;

    for(int y = 0; y < 8; ++y)
    {
        DWORD* row = (DWORD*)((BYTE*)locked.pBits + y * locked.Pitch);
        for(int x = 0; x < 8; ++x)
        {
            if(x < 4 && y < 4)
                row[x] = COL_RED;
            else if(x >= 4 && y < 4)
                row[x] = COL_GREEN;
            else if(x < 4)
                row[x] = COL_BLUE;
            else
                row[x] = COL_WHITE;
        }
    }
}

static void build_pixel_shader(D3DPIXELSHADERDEF* shader)
{
    memset(shader, 0, sizeof(*shader));
    shader->PSCombinerCount = PS_COMBINERCOUNT(1, 0);
    shader->PSTextureModes = PS_TEXTUREMODES_PROJECT2D;
    shader->PSRGBInputs[0] = PS_COMBINERINPUTS(
        PS_REGISTER_T0 | PS_INPUTMAPPING_UNSIGNED_IDENTITY | PS_CHANNEL_RGB,
        PS_REGISTER_V0 | PS_INPUTMAPPING_UNSIGNED_IDENTITY | PS_CHANNEL_RGB,
        PS_REGISTER_ZERO, PS_REGISTER_ZERO);
    shader->PSRGBOutputs[0] = PS_COMBINEROUTPUTS(
        PS_REGISTER_DISCARD, PS_REGISTER_DISCARD, PS_REGISTER_R0, 0);
    shader->PSAlphaInputs[0] = PS_COMBINERINPUTS(
        PS_REGISTER_T0 | PS_INPUTMAPPING_UNSIGNED_IDENTITY | PS_CHANNEL_ALPHA,
        PS_REGISTER_V0 | PS_INPUTMAPPING_UNSIGNED_IDENTITY | PS_CHANNEL_ALPHA,
        PS_REGISTER_ZERO, PS_REGISTER_ZERO);
    shader->PSAlphaOutputs[0] = PS_COMBINEROUTPUTS(
        PS_REGISTER_DISCARD, PS_REGISTER_DISCARD, PS_REGISTER_R0, 0);
}

void __cdecl main()
{
    xt_begin("d3d_vsh_texture");

    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    xt_chk("d3d.object_ok", 1, d3d != NULL);

    D3DPRESENT_PARAMETERS present;
    ZeroMemory(&present, sizeof(present));
    present.BackBufferWidth = 640;
    present.BackBufferHeight = 480;
    present.BackBufferFormat = D3DFMT_X8R8G8B8;
    present.BackBufferCount = 1;
    present.SwapEffect = D3DSWAPEFFECT_DISCARD;

    D3DDevice* device = NULL;
    HRESULT hr = d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                   D3DCREATE_HARDWARE_VERTEXPROCESSING,
                                   &present, &device);
    xt_chk("d3d.device_ok", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || device == NULL)
        xt_end_and_exit();

    D3DTexture* texture = D3DDevice_CreateTexture2(
        8, 8, 1, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DRTYPE_TEXTURE);
    xt_chk("texture.create_ok", 1, texture != NULL);
    if(texture == NULL)
        xt_end_and_exit();
    fill_texture(texture);

    const DWORD declaration[] = {
        D3DVSD_STREAM(0),
        D3DVSD_REG(0, D3DVSDT_FLOAT4),
        D3DVSD_REG(1, D3DVSDT_D3DCOLOR),
        D3DVSD_REG(2, D3DVSDT_FLOAT4),
        D3DVSD_END()
    };
    DWORD vertexShader = 0;
    hr = D3DDevice_CreateVertexShader(declaration, g_CpuBridgeShader,
                                      &vertexShader, 0);
    xt_chk("vsh.create_ok", 1, SUCCEEDED(hr) && vertexShader != 0);

    D3DPIXELSHADERDEF pixelDefinition;
    build_pixel_shader(&pixelDefinition);
    DWORD pixelShader = 0;
    D3DDevice_CreatePixelShader(&pixelDefinition, &pixelShader);
    xt_chk("psh.create_ok", 1, pixelShader != 0);

    // After projection by q=3, every vertex has (u,v)=(0.25,0.25), selecting
    // the red quadrant. A two-component bridge instead samples (0.75,0.75),
    // selecting white and making the regression unambiguous.
    const VERTEX quad[6] = {
        { { -0.75f, 0.75f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } },
        { { -0.25f, 0.75f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } },
        { { -0.75f, 0.25f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } },
        { { -0.25f, 0.75f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } },
        { { -0.25f, 0.25f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } },
        { { -0.75f, 0.25f, 0.5f, 1.0f }, COL_WHITE, { 0.75f, 0.75f, 0.0f, 3.0f } }
    };

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COL_CLEAR, 1.0f, 0);
    D3DDevice_SetRenderState_CullMode(D3DCULL_NONE);
    D3DDevice_SetTextureStageState(0, D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP);
    D3DDevice_SetTextureStageState(0, D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP);
    D3DDevice_SetTextureStageState(0, D3DTSS_MINFILTER, D3DTEXF_POINT);
    D3DDevice_SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTEXF_POINT);
    D3DDevice_SetTexture(0, texture);
    D3DDevice_SetVertexShader(vertexShader);
    D3DDevice_SetPixelShader(pixelShader);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, quad, sizeof(VERTEX));

    // Sample one green texel in a non-square registered atlas. The
    // projected coordinates (5.5, 2.5) must use the two different extents.
    BYTE* block = (BYTE*)D3D_AllocContiguousMemory(
        D3DTEXTURE_ALIGNMENT + 64 * 8, D3DTEXTURE_ALIGNMENT);
    xt_chk("atlas.alloc_ok", 1, block != NULL);
    if(block == NULL)
        xt_end_and_exit();
    D3DTexture* atlas = (D3DTexture*)block;
    ZeroMemory(atlas, sizeof(*atlas));
    XGSetTextureHeader(16, 8, 1, 0, D3DFMT_LIN_A8R8G8B8, D3DPOOL_DEFAULT,
                       atlas, D3DTEXTURE_ALIGNMENT, 64);
    DWORD* pixels = (DWORD*)(block + D3DTEXTURE_ALIGNMENT);
    for(int j = 0; j < 16 * 8; ++j)
        pixels[j] = j == 2 * 16 + 5 ? COL_GREEN : COL_WHITE;
    D3DTexture_Register(atlas, block);
    VERTEX right[6];
    for(int i = 0; i < 6; ++i)
    {
        right[i] = quad[i];
        right[i].position[0] += 1.0f;
        right[i].texCoord[0] = 16.5f;
        right[i].texCoord[1] = 7.5f;
    }
    D3DDevice_SetTexture(0, atlas);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, right, sizeof(VERTEX));

    // Submit the same layout through NV097_INLINE_ARRAY below the first quad.
    for(int k = 0; k < 6; ++k)
        right[k].position[1] -= 1.0f;
    const DWORD words = sizeof(right) / sizeof(DWORD);
    DWORD* push = D3DDevice_BeginPush(5 + words);
    xt_chk("push.begin_ok", 1, push != NULL);
    if(push == NULL)
        xt_end_and_exit();
    *push++ = 0x000417FC;
    *push++ = D3DPT_TRIANGLELIST;
    *push++ = 0x40001818 | (words << 18);
    memcpy(push, right, sizeof(right));
    push += words;
    *push++ = 0x000417FC;
    *push++ = 0;
    D3DDevice_EndPush(push);
    // Register a static green quad. Patch only its inline vertices for
    // a second draw beside it, sampling a white texel in the same atlas.
    if(!xt_is_hle_patched((const void*)D3DResource_Register) ||
       !xt_is_hle_patched((const void*)D3DDevice_RunPushBuffer))
    {
        xt_chk("push.register_replay_hooks", 1, 0);
        xt_end_and_exit();
    }
    DWORD program[5 + words];
    DWORD patches[3 + words];
    program[0] = 0x000417FC;
    program[1] = D3DPT_TRIANGLELIST;
    program[2] = 0x40001818 | (words << 18);
    program[3 + words] = 0x000417FC;
    program[4 + words] = 0;
    patches[0] = sizeof(right);
    patches[1] = 3 * sizeof(DWORD);
    patches[2 + words] = 0xFFFFFFFF;
    for(int n = 0; n < 6; ++n)
    {
        right[n].position[0] = quad[n].position[0] * 0.25f;
        right[n].position[1] = quad[n].position[1];
    }
    memcpy(program + 3, right, sizeof(right));
    D3DPushBuffer registered;
    ZeroMemory(&registered, sizeof(registered));
    registered.Common = D3DCOMMON_TYPE_PUSHBUFFER | 1;
    registered.Size = registered.AllocationSize = sizeof(program);
    D3DResource_Register(&registered, program);
    D3DDevice_RunPushBuffer(&registered, NULL);
    for(int m = 0; m < 6; ++m)
    {
        right[m].position[0] += 0.25f;
        right[m].texCoord[0] = 1.5f;
    }
    memcpy(patches + 2, right, sizeof(right));
    D3DFixup fixup;
    ZeroMemory(&fixup, sizeof(fixup));
    fixup.Data = (DWORD)patches;
    fixup.Next = fixup.Size = sizeof(patches);
    D3DDevice_RunPushBuffer(&registered, &fixup);

    // Reuse an HLE recording, changing the position and texel before the
    // vertex shader runs. Neither replay may modify the saved source.
    if(!xt_is_hle_patched((const void*)D3DDevice_CreatePushBuffer2) ||
       !xt_is_hle_patched((const void*)D3DDevice_BeginPushBuffer) ||
       !xt_is_hle_patched((const void*)D3DDevice_EndPushBuffer) ||
       !xt_is_hle_patched((const void*)D3DDevice_GetPushBufferOffset))
    {
        xt_chk("push.record_hooks", 1, 0);
        xt_end_and_exit();
    }
    D3DPushBuffer* recorded = D3DDevice_CreatePushBuffer2(4096, TRUE);
    if(!recorded)
    {
        xt_chk("push.record_create", 1, 0);
        xt_end_and_exit();
    }
    for(int a = 0; a < 6; ++a)
    {
        right[a].position[1] -= 1.0f;
    }
    D3DDevice_BeginPushBuffer(recorded);
    DWORD start = 0, end = 0;
    D3DDevice_GetPushBufferOffset(&start);
    D3DDevice_DrawVerticesUP(D3DPT_TRIANGLELIST, 6, right, sizeof(VERTEX));
    D3DDevice_GetPushBufferOffset(&end);
    xt_chk("push.record_length", 1, end - start >= sizeof(right) + 12);
    xt_chk("push.record_end", S_OK, D3DDevice_EndPushBuffer());
    patches[1] = start + 12;
    for(int b = 0; b < 6; ++b)
    {
        right[b].position[0] -= 0.25f;
        right[b].texCoord[0] = 16.5f;
    }
    memcpy(patches + 2, right, sizeof(right));
    D3DDevice_RunPushBuffer(recorded, &fixup);
    D3DDevice_RunPushBuffer(recorded, NULL);
    // Resolve a patched NV097 texture offset against another live stage.
    // The mask writes red and blue only, turning the white texel magenta.
    D3DDevice_SetTexture(0, texture);
    D3DDevice_SetTexture(1, atlas);
    DWORD packet[11 + words];
    packet[0] = 0x00041B00;
    packet[1] = texture->Data;
    packet[2] = 0x00040358;
    packet[3] = 0x00010001;
    memcpy(packet + 4, program, sizeof(program));
    packet[9 + words] = 0x00040358;
    packet[10 + words] = 0x01010101;
    for(int f = 0; f < 6; ++f)
    {
        right[f].position[0] += 0.75f;
        right[f].position[1] += 0.5f;
        right[f].texCoord[0] = 1.5f;
    }
    memcpy(packet + 7, right, sizeof(right));
    D3DPushBuffer state;
    ZeroMemory(&state, sizeof(state));
    state.Common = D3DCOMMON_TYPE_PUSHBUFFER | 1;
    state.Size = state.AllocationSize = sizeof(packet);
    D3DResource_Register(&state, packet);
    DWORD change[] = { 4, 4, atlas->Data, 0xFFFFFFFF };
    fixup.Data = (DWORD)change;
    fixup.Next = fixup.Size = sizeof(change);
    typedef HRESULT (WINAPI *RunHook)(D3DPushBuffer*, D3DFixup*);
    RunHook run = (RunHook)D3DDevice_RunPushBuffer;
    xt_chk("push.texture_ref", S_OK, run(&state, &fixup));
    xt_chk("push.texture_private", 1, packet[1] == texture->Data);
    change[2] = 0xDEADBEEF;
    xt_chk("push.unknown_texture", 1, FAILED(run(&state, &fixup)));
    D3DDevice_SetTexture(1, NULL);
    // Split a pair of triangles across two DRAW_ARRAYS packets.
    for(int q = 0; q < 6; ++q)
    {
        right[q].position[0] -= 1.25f;
        right[q].texCoord[0] = 16.5f;
    }
    BYTE* vbBlock = (BYTE*)D3D_AllocContiguousMemory(128 + sizeof(right), 128);
    if(!vbBlock)
        xt_end_and_exit();
    ZeroMemory(vbBlock, 128);
    memcpy(vbBlock + 128, right, sizeof(right));
    IDirect3DVertexBuffer8* vb = (IDirect3DVertexBuffer8*)vbBlock;
    XGSetVertexBufferHeader(sizeof(right), 0, 0, D3DPOOL_DEFAULT, vb, 128);
    D3DVertexBuffer_Register(vb, vbBlock);
    D3DDevice_SetStreamSource(0, vb, sizeof(VERTEX));
    DWORD arrays[] = { 0x000417FC, D3DPT_TRIANGLELIST, 0x40081810, 0x01000000,
                       0x03000002, 0x000417FC, 0 };
    D3DPushBuffer bound;
    ZeroMemory(&bound, sizeof(bound));
    bound.Common = D3DCOMMON_TYPE_PUSHBUFFER | 1;
    bound.Size = bound.AllocationSize = sizeof(arrays);
    D3DResource_Register(&bound, arrays);
    xt_chk("push.draw_arrays", S_OK, run(&bound, NULL));
    D3DDevice_SetStreamSource(0, NULL, 0);
    D3DDevice_SetPixelShader(0);

    // A fixed-function inline quad must use the active FVF after the switch.
    struct COLOR_VERTEX { float x, y, z, rhw; DWORD color; };
    const COLOR_VERTEX colored[] = {
        { 16, 280, 0, 1, COL_WHITE }, { 16, 340, 0, 1, COL_WHITE },
        { 96, 340, 0, 1, COL_WHITE }, { 96, 280, 0, 1, COL_WHITE }
    };
    D3DDevice_SetTexture(0, NULL);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    D3DDevice_SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    D3DDevice_SetVertexShader(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    const DWORD colorWords = sizeof(colored) / sizeof(DWORD);
    push = D3DDevice_BeginPush(5 + colorWords);
    if(!push)
        xt_end_and_exit();
    *push++ = 0x000417FC;
    *push++ = D3DPT_QUADLIST;
    *push++ = 0x40001818 | (colorWords << 18);
    memcpy(push, colored, sizeof(colored));
    push += colorWords;
    *push++ = 0x000417FC;
    *push++ = 0;
    D3DDevice_EndPush(push);

    // An object-space FVF inline quad takes the same path and is
    // transformed through the identity matrices to the centre-left block.
    struct OBJECT_VERTEX { float x, y, z; DWORD color; };
    const OBJECT_VERTEX object[] = {
        { -0.50f, -0.25f, 0.0f, COL_GREEN }, { -0.50f, 0.00f, 0.0f, COL_GREEN },
        { 0.00f, -0.25f, 0.0f, COL_GREEN }, { 0.00f, 0.00f, 0.0f, COL_GREEN }
    };
    D3DDevice_SetVertexShader(D3DFVF_XYZ | D3DFVF_DIFFUSE);
    const DWORD objectWords = sizeof(object) / sizeof(DWORD);
    push = D3DDevice_BeginPush(5 + objectWords);
    if(!push)
        xt_end_and_exit();
    *push++ = 0x000417FC;
    *push++ = D3DPT_TRIANGLESTRIP;
    *push++ = 0x40001818 | (objectWords << 18);
    memcpy(push, object, sizeof(object));
    push += objectWords;
    *push++ = 0x000417FC;
    *push++ = 0;
    D3DDevice_EndPush(push);

    D3DSurface* backBuffer = D3DDevice_GetBackBuffer2(0);
    xt_chk("d3d.backbuffer_ok", 1, backBuffer != NULL);
    if(backBuffer != NULL)
    {
        D3DLOCKED_RECT locked;
        locked.pBits = NULL;
        D3DSurface_LockRect(backBuffer, &locked, NULL, D3DLOCK_READONLY);
        xt_chk("d3d.lock_ok", 1, locked.pBits != NULL);
        if(locked.pBits != NULL)
        {
            xt_chk_u32("vsh.projected_texture", COL_RED & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 160, 120));
            xt_chk_u32("vsh.registered_atlas", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 480, 120));
            xt_chk_u32("vsh.original_push", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 280, 120));
            xt_chk_u32("vsh.fixed_push", COL_WHITE & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 360, 120));
            xt_chk_u32("vsh.record_patched", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 280, 360));
            xt_chk_u32("vsh.record_original", COL_WHITE & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 360, 360));
            xt_chk_u32("vsh.inline_atlas", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 480, 360));
            xt_chk_u32("vsh.inline_fvf", COL_WHITE & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 56, 310));
            xt_chk_u32("vsh.inline_object_fvf", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 240, 270));
            xt_chk_u32("vsh.draw_arrays", COL_GREEN & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 120, 240));
            xt_chk_u32("vsh.texture_mask", 0x00FF00FF,
                       read_pixel(locked.pBits, locked.Pitch, 520, 240));
            xt_chk_u32("vsh.clear", COL_CLEAR & 0x00FFFFFF,
                       read_pixel(locked.pBits, locked.Pitch, 160, 360));
        }
    }

    xt_end_and_exit();
}
