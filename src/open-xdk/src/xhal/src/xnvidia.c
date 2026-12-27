// ************************************************************************************
//
//
//								 NVidia.c
//                       First Version by Bigboy
//
//
//
// Massive thanks go to SNK for help with RAW NVidia stuff
//
//
//
//  Revision		By				Comment
//  --------		--				-------
//	1.0             Bigboy          Basic control of the NVidia hardware
//  1.1             Bigboy          added support for 16bit screen modes.
//
// ************************************************************************************

#include <open-xdk/openxdk.h>
#include "xhal/xnvidia.h"
#include "xhal/xvga_def.h"

u32 _Framebuffer;

// ************************************************************************************
//
//
//
//
// ************************************************************************************

//********************************************************
//
// Name:		NVSetScreenAddress
// Function:   	Set screen address, and do a WaitVBlank()
//
// In:			None
// Out:			None
//
//********************************************************
void NVSetScreenAddress(void)
{
    // while(CRTC_READ(NV_INPUT_STATUS) & 0x08);		// Wait for VBLANK to start

    // swap buffers around
    FrontBuffer ^= BackBuffer;
    BackBuffer ^= FrontBuffer;
    FrontBuffer ^= BackBuffer;

    if(FrontBuffer && BackBuffer)
    {
        CRTC_WRITEL(NV_CRTC_FB_ADDR, FrontBuffer);
    }

    // while(!(CRTC_READ(NV_INPUT_STATUS) & 0x08));	// Wait till start of frame.... Why?
}

//********************************************************
//
// Name:		NVSetBPP
// Function:   	change the screens Bits per pixel
//
// In:			_32BITCOLOUR
//				_16BITCOLOUR
//				_8BITCOLOUR
// Out:			none
//
//********************************************************
void NVSetBPP(int mode)
{
    u8 reg;
    // Unlock extra regs
    CRTC_WRITE(NV_CRTC_INDEX, NV_CRTC_REGS_LOCK);
    CRTC_WRITE(NV_CRTC_DATA, NV_CRTC_UNLOCK_VALUE);

    CRTC_WRITE(NV_CRTC_INDEX, NV_CRTC_PIXEL); // Get current
    reg = CRTC_READ(NV_CRTC_DATA);

    // KeepTV and frequ, drop BPP mode
    reg &= NV_BPP_MASK;
    switch(mode)
    {
        case _32BITCOLOUR: reg |= NV_32BPP; break;
        case _16BITCOLOUR: reg |= NV_16BPP; break;
        case _8BITCOLOUR: reg |= NV_8BPP; break;
    }
    CRTC_WRITE(NV_CRTC_DATA, reg);
}

//********************************************************
//
// Name:		NVSetBPP
// Function:   	change the screens Bits per pixel
//
// In:			_32BITCOLOUR
//				_16BITCOLOUR
//				_8BITCOLOUR
// Out:			none
//
//********************************************************
int NVSetVideoMode(u32 dwResolution, u32 dwPixelFormat)
{
    PVOID vOldFramebuffer;
    u8* vNewFramebuffer;
    ULONG TotalSize;
    ULONG Pitch;

    switch(dwResolution)
    {
        case RES_640X480:
            Pitch = 640;
            TotalSize = Pitch * 480;
            break;

        case RES_720X480:
            Pitch = 720;
            TotalSize = Pitch * 480;
            break;

        case RES_800X600:
            Pitch = 800;
            TotalSize = Pitch * 600;
            break;

        case RES_1024X768:
            Pitch = 1024;
            TotalSize = Pitch * 768;
            break;

        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }

    switch(dwPixelFormat)
    {
        case _16BITCOLOUR:
        case _32BITCOLOUR:
            // Both modes currently use a 32-bit framebuffer.
            TotalSize *= 4;
            break;

        default:
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
    }

    // Allocate a double buffer
    TotalSize *= 2;
    vOldFramebuffer = AvGetSavedDataAddress();

    if(MmQueryAllocationSize(vOldFramebuffer) < (TotalSize + 0x40))
    {
        vNewFramebuffer = MmAllocateContiguousMemoryEx(
            (TotalSize + 0x40),
            0x0000000,
            0xFFFFFFF,
            0,
            0x404);

        if(!vNewFramebuffer)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return FALSE;
        }

        RtlMoveMemory((PVOID)vNewFramebuffer, (PVOID)vOldFramebuffer, 0x40);

        // Wait for vblank start
        while(CRTC_READ(NV_INPUT_STATUS) & 0x08u)
            ;

        AvSetSavedDataAddress(vNewFramebuffer);

        MmFreeContiguousMemory(vOldFramebuffer);

        MmPersistContiguousMemory(
            vNewFramebuffer,
            TotalSize + 0x40,
            TRUE);
    }
    else
    {
        // Reuse the same buffer
        vNewFramebuffer = vOldFramebuffer;

        // Wait for vblank start
        while(CRTC_READ(NV_INPUT_STATUS) & 0x08u)
            ;
    }

    _FrontBuffer = (u32)(vNewFramebuffer + 0x40);
    _BackBuffer = _FrontBuffer + (TotalSize / 2);

    FrontBuffer = (u32)MmGetPhysicalAddress((void*)_FrontBuffer);
    BackBuffer = FrontBuffer + (TotalSize / 2);

    RtlZeroMemory((PVOID)_FrontBuffer, TotalSize);

    // if (bPAL60)
    /*	{
            BYTE	bPixelMode;

            // Unlock extra regs
            CRTC_WRITE(NV_CRTC_INDEX, NV_CRTC_REGS_LOCK);
            CRTC_WRITE(NV_CRTC_DATA, NV_CRTC_UNLOCK_VALUE);

            // Read the current pixel mode, add the PAL flag and rewrite
            CRTC_WRITE(NV_CRTC_INDEX, NV_CRTC_PIXEL);
            bPixelMode = CRTC_READ(NV_CRTC_DATA);
            bPixelMode &= ~NV_PAL;
            CRTC_WRITE(NV_CRTC_DATA, bPixelMode);
        }
    */
    return TRUE;
}

//********************************************************
//
// Name:		NVSetClippingRectangle
// Function:
//
//********************************************************
VOID NVSetClippingRectangle(u32 x1, u32 y1, u32 x2, u32 y2)
{
    PNV_CLIP Clip = NVPTR_CLIP;
    int Height = y2 - y1 + 1;
    int Width = x2 - x1 + 1;

    NV_WAIT_FIFO(Clip, 2);
    Clip->TopLeft = (y1 << 16u) | (x1 & 0xffffu);
    Clip->WidthHeight = (Height << 16) | Width;
}

//**************************************************************
//
// Name:		NVSetFlickerFilter
// Function:   	Set flicker fixer to various settings
//				0 = off, and from 1 to 5.(we use 1 as default)
//
//**************************************************************
int NVSetFlickerFilter(DWORD dwLevel)
{
    if(dwLevel > 5) return -1;

    AvSendTVEncoderOption((PVOID)NV_REGBASE, AV_OPTION_SET_FLICKER_FILTER, (ULONG)dwLevel, NULL);
    return 0;
}
