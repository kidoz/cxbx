// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->xg_emulation.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#define _CXBXKRNL_INTERNAL
#define _XBOXKRNL_LOCAL_

#undef FIELD_OFFSET // prevent macro redefinition warnings
#define POINTER_64 __ptr64

#include <windows.h>

#include <bit>
#include <cstdint>
#include <vector>

#include "emulation_runtime.h"
#include "win32/native_call.h"
#include "fs_emulation.h"

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace NtDll
{
#include "ntdll_emulation.h"
};

using VOID = void;

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#define DIRECT3D_VERSION 0x0800
#include <d3d8.h>
#include "xg_emulation.h"
}; // namespace XTL

extern "C" BYTE* EmuResolvePhysicalHostSpan(ULONG Address, ULONG Size);
extern "C" bool EmuWritePhysicalMapBytesFromHle(ULONG Address, const BYTE* Data, ULONG Size);

static void EmuXGCopyToGuest(void* Destination, const void* Source, size_t Size)
{
    if(Size == 0)
    {
        return;
    }

    if(EmuWritePhysicalMapBytesFromHle((ULONG)(ULONG_PTR)Destination,
                                       (const BYTE*)Source, (ULONG)Size))
    {
        return;
    }

    memcpy(Destination, Source, Size);
}

static bool EmuXGTextureTraceEnabled()
{
    static int enabled = -1;
    if(enabled < 0)
    {
        char value[2] = {};
        enabled = GetEnvironmentVariableA(
                      "CXBX_TEX_TRACE", value, sizeof(value)) != 0
                      ? 1
                      : 0;
    }
    return enabled == 1;
}

// ******************************************************************
// * func: EmuXGIsSwizzledFormat
// ******************************************************************
PVOID WINAPI XTL::EmuXGIsSwizzledFormat(
    XTL::D3DFORMAT Format)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuXapi (0x%X): EmuXGIsSwizzledFormat\n"
               "(\n"
               "   Format              : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), Format);
        EmuSwapFS(); // Xbox FS
    }
#endif

    return FALSE;
}

// Interleave only the bits present in each dimension. For a non-square
// texture the longer axis owns the remaining high bits.
struct SwizzleMasks
{
    DWORD x = 0;
    DWORD y = 0;
    DWORD z = 0;
};

static SwizzleMasks EmuXGSwizzleMasks(DWORD width, DWORD height, DWORD depth)
{
    SwizzleMasks masks;
    DWORD output = 1;
    for(DWORD bit = 1; bit != 0 && (bit < width || bit < height || bit < depth); bit <<= 1)
    {
        if(bit < width)
        {
            masks.x |= output;
            output <<= 1;
        }
        if(bit < height)
        {
            masks.y |= output;
            output <<= 1;
        }
        if(bit < depth)
        {
            masks.z |= output;
            output <<= 1;
        }
    }
    return masks;
}

static DWORD EmuXGSpreadBits(DWORD value, DWORD mask)
{
    DWORD result = 0;
    while(mask != 0)
    {
        if(value & 1)
        {
            result |= mask & (0u - mask);
        }
        mask &= mask - 1;
        value >>= 1;
    }
    return result;
}

// ******************************************************************
// * func: EmuXGSwizzleRect
// ******************************************************************
VOID WINAPI XTL::EmuXGSwizzleRect(
    LPCVOID pSource,
    DWORD Pitch,
    LPCRECT pRect,
    LPVOID pDest,
    DWORD Width,
    DWORD Height,
    CONST LPPOINT pPoint,
    DWORD BytesPerPixel)
{
    EmuSwapFS(); // Win2k/XP FS

    if(EmuXGTextureTraceEnabled())
    {
        printf("TEX| xg-swizzle source=0x%.08lX pitch=%lu dest=0x%.08lX "
               "%lux%lu bpp=%lu rect=0x%.08lX point=0x%.08lX\n",
               reinterpret_cast<unsigned long>(pSource),
               static_cast<unsigned long>(Pitch),
               reinterpret_cast<unsigned long>(pDest),
               static_cast<unsigned long>(Width),
               static_cast<unsigned long>(Height),
               static_cast<unsigned long>(BytesPerPixel),
               reinterpret_cast<unsigned long>(pRect),
               reinterpret_cast<unsigned long>(pPoint));
        fflush(stdout);
    }

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXGSwizzleRect\n"
               "(\n"
               "   pSource             : 0x%.08X\n"
               "   Pitch               : 0x%.08X\n"
               "   pRect               : 0x%.08X\n"
               "   pDest               : 0x%.08X\n"
               "   Width               : 0x%.08X\n"
               "   Height              : 0x%.08X\n"
               "   pPoint              : 0x%.08X\n"
               "   BytesPerPixel       : 0x%.08X\n"
               ");\n",
               GetCurrentThreadId(), pSource, Pitch, pRect, pDest, Width, Height,
               pPoint, BytesPerPixel);
    }
#endif

    const LONG left = pRect ? pRect->left : 0;
    const LONG top = pRect ? pRect->top : 0;
    const LONG dx = pPoint ? pPoint->x : 0;
    const LONG dy = pPoint ? pPoint->y : 0;
    if(!pSource || !pDest || !std::has_single_bit(Width) || !std::has_single_bit(Height) ||
       left < 0 || top < 0 || dx < 0 || dy < 0 ||
       static_cast<DWORD>(dx) >= Width || static_cast<DWORD>(dy) >= Height ||
       (pRect && (pRect->right <= left || pRect->bottom <= top)) ||
       BytesPerPixel == 0 || Width > MAXDWORD / Height / BytesPerPixel)
    {
        EmuSwapFS();
        return;
    }

    const DWORD requestedWidth = pRect ? static_cast<DWORD>(pRect->right - left) : Width;
    const DWORD requestedHeight = pRect ? static_cast<DWORD>(pRect->bottom - top) : Height;
    const DWORD columns = min(requestedWidth, Width - dx);
    const DWORD rows = min(requestedHeight, Height - dy);
    const std::uint64_t rowEnd = (static_cast<std::uint64_t>(left) + columns) * BytesPerPixel;
    const std::uint64_t stride = Pitch ? Pitch : rowEnd;
    if(rowEnd > stride || stride > MAXDWORD ||
       (static_cast<std::uint64_t>(top) + rows - 1) * stride + rowEnd >
           MAXDWORD - reinterpret_cast<std::uintptr_t>(pSource) ||
       Width * Height * BytesPerPixel > MAXDWORD - reinterpret_cast<std::uintptr_t>(pDest))
    {
        EmuSwapFS();
        return;
    }

    // Resolve a backed Xbox texture once per upload. An alias that spans
    // allocations or shadow pages still needs translation at each write.
    BYTE* const backing = EmuResolvePhysicalHostSpan(
        reinterpret_cast<ULONG>(pDest), Width * Height * BytesPerPixel);
    const auto masks = EmuXGSwizzleMasks(Width, Height, 1);
    const DWORD firstU = EmuXGSpreadBits(dx, masks.x);
    DWORD v = EmuXGSpreadBits(dy, masks.y);
    for(DWORD y = 0; y < rows; ++y)
    {
        const auto* source = static_cast<const BYTE*>(pSource) +
                             (top + y) * static_cast<DWORD>(stride) + left * BytesPerPixel;
        DWORD u = firstU;
        for(DWORD x = 0; x < columns; ++x)
        {
            const DWORD offset = (u | v) * BytesPerPixel;
            const auto* pixel = source + x * BytesPerPixel;
            if(backing != nullptr)
            {
                memcpy(backing + offset, pixel, BytesPerPixel);
            }
            else
            {
                EmuXGCopyToGuest(static_cast<BYTE*>(pDest) + offset, pixel, BytesPerPixel);
            }
            u = (u - masks.x) & masks.x;
        }
        v = (v - masks.y) & masks.y;
    }

    EmuSwapFS(); // Xbox FS

    return;
}

// ******************************************************************
// * func: EmuXGUnswizzleRect
// ******************************************************************
VOID WINAPI XTL::EmuXGUnswizzleRect(
    PVOID pSrcBuff,
    DWORD dwWidth,
    DWORD dwHeight,
    DWORD dwDepth,
    PVOID pDstBuff,
    DWORD dwPitch,
    RECT rSrc,
    POINT poDst,
    DWORD dwBPP)
{
    const auto masks = EmuXGSwizzleMasks(dwWidth, dwHeight, dwDepth);
    DWORD dwW = 0;

    // A title can register a texture whose declared dimensions imply more
    // swizzled source bytes than its actual data buffer holds; the Morton walk
    // below then reads past the source and faults (Turok's Resource_Register
    // path, EmuXGUnswizzleRect source overrun). pSrcBuff is a host pointer above
    // the guest-physical window, so an SEH guard catches the overrun without
    // disturbing the MMIO/physical fault path -- abandon the copy and keep the
    // partially unswizzled texture rather than killing the process (one wrong
    // texture beats a dead title, matching Resource_Register's other guards).
    cxbx::platform::TryNativeCall([&]
                                  {
        for(DWORD z = 0; z < dwDepth; z++)
        {
            DWORD dwV = 0;

            for(DWORD y = 0; y < dwHeight; y++)
            {
                DWORD dwU = 0;

                for(DWORD x = 0; x < dwWidth; x++)
                {
                    memcpy(pDstBuff, &((BYTE*)pSrcBuff)[(dwU | dwV | dwW) * dwBPP], dwBPP);
                    pDstBuff = (PVOID)(((DWORD)pDstBuff) + dwBPP);

                    dwU = (dwU - masks.x) & masks.x;
                }
                pDstBuff = (PVOID)(((DWORD)pDstBuff) + (dwPitch - dwWidth * dwBPP));
                dwV = (dwV - masks.y) & masks.y;
            }
            dwW = (dwW - masks.z) & masks.z;
        } });
}
