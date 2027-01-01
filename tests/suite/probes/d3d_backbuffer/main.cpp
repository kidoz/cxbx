// Back-buffer identity and preserved contents across flip-chain presents.

#include "xdk_xtrace.h"

static const D3DCOLOR COLOR_A = 0xFF204060;
static const D3DCOLOR COLOR_B = 0xFF609030;
static const D3DCOLOR COLOR_C = 0xFFB04070;

static DWORD read_center(D3DSurface* surface)
{
    D3DLOCKED_RECT lock;
    ZeroMemory(&lock, sizeof(lock));
    if(surface == NULL || FAILED(surface->LockRect(&lock, NULL, D3DLOCK_READONLY)) ||
       lock.pBits == NULL)
    {
        return 0;
    }
    const DWORD pixel = *reinterpret_cast<DWORD*>(
        static_cast<BYTE*>(lock.pBits) + 240 * lock.Pitch + 320 * 4);
    surface->UnlockRect();
    return pixel & 0x00FFFFFF;
}

void __cdecl main()
{
    xt_begin("d3d_backbuffer");

    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp;
    ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 2;
    pp.SwapEffect = D3DSWAPEFFECT_FLIP;

    D3DDevice* device = NULL;
    const HRESULT hr = d3d != NULL ? d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                                       D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device)
                                   : E_FAIL;
    xt_chk("d3d.bb_device", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || device == NULL)
    {
        xt_end_and_exit();
    }

    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COLOR_A, 1.0f, 0);
    xt_chk("d3d.bb_swap_a", S_OK, D3DDevice_Swap(D3DSWAP_DEFAULT));
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COLOR_B, 1.0f, 0);
    xt_chk("d3d.bb_swap_b", S_OK, D3DDevice_Swap(D3DSWAP_DEFAULT));
    D3DDevice_Clear(0, NULL, D3DCLEAR_TARGET, COLOR_C, 1.0f, 0);
    xt_chk("d3d.bb_swap_c", S_OK, D3DDevice_Swap(D3DSWAP_DEFAULT));

    D3DSurface* zero = D3DDevice_GetBackBuffer2(0);
    D3DSurface* one = D3DDevice_GetBackBuffer2(1);
    xt_chk("d3d.bb_distinct", 1, zero != NULL && one != NULL && zero != one);
    xt_chk_u32("d3d.bb_zero_latest", COLOR_C & 0x00FFFFFF, read_center(zero));
    xt_chk_u32("d3d.bb_one_previous", COLOR_B & 0x00FFFFFF, read_center(one));

    xt_end_and_exit();
}
