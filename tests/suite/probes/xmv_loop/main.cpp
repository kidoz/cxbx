// Automatic full-loop playback through the native XDK XMV decoder.

#include "xdk_xtrace.h"
#include <xmv.h>

static bool snapshot(IDirect3DSurface8* surface, BYTE* bytes, bool compare)
{
    D3DLOCKED_RECT lock;
    ZeroMemory(&lock, sizeof(lock));
    if(FAILED(surface->LockRect(&lock, NULL, D3DLOCK_READONLY)) || !lock.pBits)
    {
        return false;
    }
    bool ok = lock.Pitch >= 1280;
    for(int row = 0; ok && row < 480; ++row)
    {
        BYTE* pixels = static_cast<BYTE*>(lock.pBits) + row * lock.Pitch;
        if(compare)
        {
            ok = memcmp(bytes + row * 1280, pixels, 1280) == 0;
        }
        else
        {
            memcpy(bytes + row * 1280, pixels, 1280);
        }
    }
    surface->UnlockRect();
    return ok;
}

void __cdecl main()
{
    xt_begin("xmv_loop");

    LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp;
    ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;

    D3DDevice* device = NULL;
    HRESULT hr = d3d != NULL ? d3d->CreateDevice(0, D3DDEVTYPE_HAL, NULL,
                                                 D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device)
                             : E_FAIL;
    xt_chk("xmv.loop_device", 1, SUCCEEDED(hr) && device != NULL);
    if(FAILED(hr) || device == NULL)
    {
        xt_end_and_exit();
    }

    XMVDecoder* decoder = NULL;
    hr = XMVDecoder_CreateDecoderForFile(
        XMVFLAG_FULL_LOOP, "D:\\Media\\Videos\\Test.xmv", &decoder);
    xt_chk("xmv.loop_create", 1, SUCCEEDED(hr) && decoder != NULL);
    if(FAILED(hr) || decoder == NULL)
    {
        xt_end_and_exit();
    }

    IDirect3DTexture8* texture = NULL;
    hr = device->CreateTexture(640, 480, 1, 0, D3DFMT_YUY2, 0, &texture);
    IDirect3DSurface8* surface = NULL;
    if(texture != NULL)
    {
        texture->GetSurfaceLevel(0, &surface);
    }
    xt_chk("xmv.loop_surface", 1, SUCCEEDED(hr) && surface != NULL);

    XMVRESULT result = XMV_NOFRAME;
    static BYTE first_frame[640 * 480 * 2];
    DWORD first = 0xFFFFFFFF;
    DWORD previous = 0;
    DWORD wrapped_at = 0;
    int frames = 0;
    bool wrapped = false;
    bool advanced_after_wrap = false;
    const DWORD begin = GetTickCount();
    if(surface != NULL)
    {
        for(int i = 0; i < 20000 && GetTickCount() - begin < 45000; ++i)
        {
            DirectSoundDoWork();
            DWORD now = 0xFFFFFFFF;
            hr = XMVDecoder_GetNextFrame(decoder, surface, &result, &now);
            if(FAILED(hr) || result == XMV_ENDOFFILE || result == XMV_FAIL)
            {
                break;
            }
            if(result != XMV_NEWFRAME)
            {
                Sleep(2);
                continue;
            }

            ++frames;
            if(first == 0xFFFFFFFF)
            {
                first = now;
                snapshot(surface, first_frame, false);
            }
            if(!wrapped && frames > 300 && snapshot(surface, first_frame, true))
            {
                wrapped = true;
                wrapped_at = frames;
            }
            else if(wrapped)
            {
                advanced_after_wrap = true;
                break;
            }
            previous = now;
        }
    }
    xt_emitf("EV   xmv.loop frames=%d first_ms=%u previous_ms=%u wrapped_ms=%u result=%d",
             frames, first, previous, wrapped_at, result);
    xt_chk("xmv.loop_decode", S_OK, hr);
    xt_chk("xmv.loop_restarted", 1, wrapped);
    xt_chk("xmv.loop_second_playback", 1, advanced_after_wrap);
    xt_chk("xmv.loop_no_eof", 1, result != XMV_ENDOFFILE);

    XMVDecoder_CloseDecoder(decoder);
    xt_end_and_exit();
}
