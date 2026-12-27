// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;; 
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['  
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P    
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,  
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   Cxbx->Win32->CxbxKrnl->D3D8.1.0.4134.cpp
// *
// *  This file is part of the Cxbx project.
// *
// *  Cxbx and Cxbe are free software; you can redistribute them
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
// *  along with this program; see the file COPYING.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************

// ******************************************************************
// * IDirect3DDevice8_SetTextureState_TexCoordIndex
// ******************************************************************
SOOVPA<10> IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_4134 =
{
    0,  // Large == 0
    10, // Count == 10

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_SetTextureState_TexCoordIndex+0x13 : shl eax, 0x07
        { 0x13, 0xC1 }, // (Offset,Value)-Pair #1
        { 0x14, 0xE0 }, // (Offset,Value)-Pair #2
        { 0x15, 0x07 }, // (Offset,Value)-Pair #3

        // IDirect3DDevice8_SetTextureState_TexCoordIndex+0x25 : cmp eax, ecx
        { 0x25, 0x3B }, // (Offset,Value)-Pair #4
        { 0x26, 0xC1 }, // (Offset,Value)-Pair #5

        // IDirect3DDevice8_SetTextureState_TexCoordIndex+0x6C : mov edi, 0x2400
        { 0x6C, 0xBF }, // (Offset,Value)-Pair #6
        { 0x6E, 0x24 }, // (Offset,Value)-Pair #7

        // IDirect3DDevice8_SetTextureState_TexCoordIndex+0xB3 : shl edx, 0x04
        { 0xB4, 0xC1 }, // (Offset,Value)-Pair #8
        { 0xB5, 0xE2 }, // (Offset,Value)-Pair #9
        { 0xB6, 0x04 }, // (Offset,Value)-Pair #10
    }
};

// ******************************************************************
// * IDirect3DDevice8_SetRenderState_CullMode
// ******************************************************************
SOOVPA<13> IDirect3DDevice8_SetRenderState_CullMode_1_0_4134 =
{
    0,  // Large == 0
    13, // Count == 13

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_SetRenderState_CullMode+0x19 : mov dword ptr [eax], 0x40308
        { 0x19, 0xC7 }, // (Offset,Value)-Pair #1
        { 0x1B, 0x08 }, // (Offset,Value)-Pair #2
        { 0x1C, 0x03 }, // (Offset,Value)-Pair #3
        { 0x1D, 0x04 }, // (Offset,Value)-Pair #4

        // IDirect3DDevice8_SetRenderState_CullMode+0x24 : add eax, 8
        { 0x24, 0x83 }, // (Offset,Value)-Pair #5
        { 0x25, 0xC0 }, // (Offset,Value)-Pair #6
        { 0x26, 0x08 }, // (Offset,Value)-Pair #7

        // IDirect3DDevice8_SetRenderState_CullMode+0x30 : retn 4
        { 0x30, 0xC2 }, // (Offset,Value)-Pair #8
        { 0x31, 0x04 }, // (Offset,Value)-Pair #9

        // IDirect3DDevice8_SetRenderState_CullMode+0x53 : add edx, 0x404
        { 0x53, 0x81 }, // (Offset,Value)-Pair #10
        { 0x54, 0xC2 }, // (Offset,Value)-Pair #11
        { 0x55, 0x04 }, // (Offset,Value)-Pair #12
        { 0x56, 0x04 }, // (Offset,Value)-Pair #13
    }
};

// ******************************************************************
// * IDirect3DDevice8_SetTransform
// ******************************************************************
SOOVPA<10> IDirect3DDevice8_SetTransform_1_0_4134 =
{
    0,  // Large == 0
    10, // Count == 10

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_SetTransform+0x16 : lea edi, [ecx+ebx+0x750]
        { 0x16, 0x8D }, // (Offset,Value)-Pair #1
        { 0x17, 0xBC }, // (Offset,Value)-Pair #2
        { 0x18, 0x19 }, // (Offset,Value)-Pair #3

        // IDirect3DDevice8_SetTransform+0x24 : repe movsd
        { 0x24, 0xF3 }, // (Offset,Value)-Pair #4
        { 0x25, 0xA5 }, // (Offset,Value)-Pair #5

        // IDirect3DDevice8_SetTransform+0x78 : fld [edx+0x3C]
        { 0x78, 0xD9 }, // (Offset,Value)-Pair #6
        { 0x79, 0x42 }, // (Offset,Value)-Pair #7
        { 0x7A, 0x3C }, // (Offset,Value)-Pair #8

        // IDirect3DDevice8_SetTransform+0x92 : jmp +0x10
        { 0x92, 0xEB }, // (Offset,Value)-Pair #9
        { 0x93, 0x10 }, // (Offset,Value)-Pair #10
    }
};

// ******************************************************************
// * IDirect3DDevice8_SetRenderState_FogColor
// ******************************************************************
SOOVPA<10> IDirect3DDevice8_SetRenderState_FogColor_1_0_4134 =
{
    0,  // Large == 0
    10, // Count == 10

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_SetRenderState_FogColor+0x07 : mov eax, [esi]
        { 0x07, 0x8B }, // (Offset,Value)-Pair #1
        { 0x08, 0x06 }, // (Offset,Value)-Pair #2

        // IDirect3DDevice8_SetRenderState_FogColor+0x09 : cmp eax, [esi+4]
        { 0x09, 0x3B }, // (Offset,Value)-Pair #3
        { 0x0A, 0x46 }, // (Offset,Value)-Pair #4
        { 0x0B, 0x04 }, // (Offset,Value)-Pair #5

        // IDirect3DDevice8_SetRenderState_FogColor+0x25 : shl edi, 0x10
        { 0x25, 0xC1 }, // (Offset,Value)-Pair #6
        { 0x26, 0xE7 }, // (Offset,Value)-Pair #7
        { 0x27, 0x10 }, // (Offset,Value)-Pair #8

        // IDirect3DDevice8_SetRenderState_FogColor+0x40 : mov [esi], eax
        { 0x40, 0x89 }, // (Offset,Value)-Pair #9
        { 0x41, 0x06 }, // (Offset,Value)-Pair #10
    }
};

// ******************************************************************
// * IDirect3DDevice8_Swap
// ******************************************************************
SOOVPA<11> IDirect3DDevice8_Swap_1_0_4134 =
{
    0,  // Large == 0
    11, // Count == 11

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_Swap+0x10 : mov ebx, 5
        { 0x10, 0xBB }, // (Offset,Value)-Pair #1
        { 0x11, 0x05 }, // (Offset,Value)-Pair #2

        // IDirect3DDevice8_Swap+0x1D : test bl, 3
        { 0x1D, 0xF6 }, // (Offset,Value)-Pair #3
        { 0x1E, 0xC3 }, // (Offset,Value)-Pair #4
        { 0x1F, 0x03 }, // (Offset,Value)-Pair #5

        // IDirect3DDevice8_Swap+0x46 : inc dword ptr [esi+0x2ABC]
        { 0x46, 0xFF }, // (Offset,Value)-Pair #6
        { 0x47, 0x86 }, // (Offset,Value)-Pair #7
        { 0x48, 0xBC }, // (Offset,Value)-Pair #8
        { 0x49, 0x2A }, // (Offset,Value)-Pair #9

        // IDirect3DDevice8_Swap+0xAE : retn 4
        { 0xAE, 0xC2 }, // (Offset,Value)-Pair #10
        { 0xAF, 0x04 }, // (Offset,Value)-Pair #11
    }
};

// ******************************************************************
// * IDirect3DDevice8_Clear
// ******************************************************************
LOOVPA<9> IDirect3DDevice8_Clear_1_0_4134 =
{
    1,  // Large == 1
    9,  // Count == 9

    -1, // XRef Not Saved
    0,  // XRef Not Used

    {
        // IDirect3DDevice8_Clear+0x0000 : sub esp, 38h
        { 0x0000, 0x83 }, // (Offset,Value)-Pair #1
        { 0x0001, 0xEC }, // (Offset,Value)-Pair #2
        { 0x0002, 0x38 }, // (Offset,Value)-Pair #3

        // IDirect3DDevice8_Clear+0x000B : mov ebx, [ebp+0x2074]
        { 0x000B, 0x8B }, // (Offset,Value)-Pair #4
        { 0x000C, 0x9D }, // (Offset,Value)-Pair #5
        { 0x000D, 0x74 }, // (Offset,Value)-Pair #6
        { 0x000E, 0x20 }, // (Offset,Value)-Pair #7

        // IDirect3DDevice8_Clear+0x0399 : retn 0x18
        { 0x0399, 0xC2 }, // (Offset,Value)-Pair #8
        { 0x039A, 0x18 }, // (Offset,Value)-Pair #9
    }
};

SOOVPA<10> IDirect3DDevice8_SetGammaRamp_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0xA1 }, { 0x0A, 0x00 }, { 0x14, 0x53 }, { 0x1E, 0x24 }, { 0x28, 0xB9 },
        { 0x33, 0x24 }, { 0x3D, 0x0E }, { 0x49, 0xC2 }, { 0x51, 0x14 }, { 0x5C, 0x00 },
    }
};

SOOVPA<10> IDirect3DDevice8_GetGammaRamp_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0xA1 }, { 0x08, 0x2A }, { 0x09, 0x00 }, { 0x0D, 0x0C }, { 0x12, 0x57 },
        { 0x16, 0x0C }, { 0x1B, 0x24 }, { 0x1F, 0xC0 }, { 0x24, 0xA5 }, { 0x29, 0x00 },
    }
};

SOOVPA<10> IDirect3DDevice8_AddRef_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0xA1 }, { 0x08, 0x04 }, { 0x09, 0x00 }, { 0x0A, 0x00 }, { 0x0B, 0x41 },
        { 0x0C, 0x89 }, { 0x0D, 0x88 }, { 0x0F, 0x04 }, { 0x11, 0x00 }, { 0x14, 0xC3 },
    }
};

SOOVPA<10> IDirect3DDevice8_Release_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x57 }, { 0x02, 0x3D }, { 0x0C, 0x00 }, { 0x12, 0x8B }, { 0x14, 0xE8 },
        { 0x1E, 0x00 }, { 0x20, 0xA3 }, { 0x2D, 0xC3 }, { 0x30, 0x87 }, { 0x36, 0xC3 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetVerticalBlankCallback_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x8B }, { 0x01, 0x44 }, { 0x02, 0x24 }, { 0x03, 0x04 }, { 0x04, 0x8B },
        { 0x05, 0x0D }, { 0x0D, 0x24 }, { 0x0E, 0x00 }, { 0x10, 0xC2 }, { 0x12, 0x00 },
    }
};

SOOVPA<12> IDirect3DDevice8_BlockUntilVerticalBlank_1_0_4134 =
{
    0, 12, -1, 0,
    {
        { 0x00, 0xA1 }, { 0x08, 0x00 }, { 0x09, 0x6A }, { 0x0A, 0x01 }, { 0x0B, 0xC7 },
        { 0x0C, 0x80 }, { 0x0F, 0x00 }, { 0x13, 0x00 }, { 0x16, 0x06 }, { 0x19, 0x24 },
        { 0x1C, 0x50 }, { 0x1E, 0x15 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetRenderTarget_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x83 }, { 0x0E, 0x24 }, { 0x1C, 0x89 }, { 0x2B, 0x50 }, { 0x35, 0xE8 },
        { 0x46, 0x85 }, { 0x54, 0x04 }, { 0x62, 0x8E }, { 0x70, 0x89 }, { 0x7F, 0xB8 },
    }
};

SOOVPA<10> IDirect3DDevice8_GetRasterStatus_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x8B }, { 0x0B, 0x00 }, { 0x17, 0x74 }, { 0x23, 0xC9 }, { 0x2F, 0x00 },
        { 0x3A, 0x81 }, { 0x46, 0x10 }, { 0x52, 0x41 }, { 0x5E, 0x00 }, { 0x6A, 0x00 },
    }
};

SOOVPA<10> IDirect3DDevice8_GetTexture_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x8B }, { 0x05, 0x0D }, { 0x0D, 0x81 }, { 0x11, 0x00 }, { 0x17, 0x12 },
        { 0x19, 0xE8 }, { 0x23, 0x0C }, { 0x29, 0x00 }, { 0x2F, 0x0C }, { 0x35, 0x00 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetTileNoWait_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x83 }, { 0x0E, 0x28 }, { 0x1C, 0x06 }, { 0x2A, 0x85 }, { 0x38, 0x24 },
        { 0x46, 0x00 }, { 0x54, 0x8B }, { 0x62, 0x52 }, { 0x71, 0x8B }, { 0x7F, 0xC4 },
    }
};

SOOVPA<20> IDirect3DDevice8_SetRenderState_MultiSampleMode_1_0_4134 =
{
    0, 20, -1, 0,
    {
        { 0x00, 0x8B }, { 0x01, 0x4C }, { 0x02, 0x24 }, { 0x03, 0x04 }, { 0x04, 0xA1 },
        { 0x12, 0x20 }, { 0x13, 0x00 }, { 0x14, 0x00 }, { 0x15, 0x3B }, { 0x16, 0x88 },
        { 0x17, 0x7C }, { 0x18, 0x20 }, { 0x19, 0x00 }, { 0x1A, 0x00 }, { 0x1B, 0x75 },
        { 0x1C, 0x0D }, { 0x1E, 0x90 }, { 0x20, 0x20 }, { 0x22, 0x00 }, { 0x25, 0xE8 },
    }
};

SOOVPA<20> IDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode_1_0_4134 =
{
    0, 20, -1, 0,
    {
        { 0x00, 0x8B }, { 0x01, 0x4C }, { 0x02, 0x24 }, { 0x03, 0x04 }, { 0x04, 0xA1 },
        { 0x12, 0x20 }, { 0x13, 0x00 }, { 0x14, 0x00 }, { 0x15, 0x3B }, { 0x16, 0x88 },
        { 0x17, 0x7C }, { 0x18, 0x20 }, { 0x19, 0x00 }, { 0x1A, 0x00 }, { 0x1B, 0x74 },
        { 0x1C, 0x0D }, { 0x1E, 0x90 }, { 0x20, 0x20 }, { 0x22, 0x00 }, { 0x25, 0xE8 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetRenderState_Dxt1NoiseEnable_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x53 }, { 0x0F, 0x20 }, { 0x1F, 0x3C }, { 0x2A, 0x46 }, { 0x38, 0x83 },
        { 0x44, 0xE8 }, { 0x54, 0x00 }, { 0x62, 0x10 }, { 0x70, 0x18 }, { 0x7F, 0x90 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetRenderState_MultiSampleMask_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x8B }, { 0x06, 0x35 }, { 0x1A, 0x46 }, { 0x1B, 0x04 }, { 0x26, 0xCE },
        { 0x27, 0xE8 }, { 0x3B, 0xC1 }, { 0x3F, 0x00 }, { 0x48, 0x04 }, { 0x51, 0x00 },
    }
};

SOOVPA<10> IDirect3DDevice8_SetShaderConstantMode_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x8B }, { 0x10, 0x74 }, { 0x1B, 0xE1 }, { 0x2A, 0x00 }, { 0x3B, 0x00 },
        { 0x43, 0xE8 }, { 0x54, 0x00 }, { 0x61, 0x68 }, { 0x73, 0x70 }, { 0x75, 0x68 },
    }
};

SOOVPA<10> Get2DSurfaceDesc_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x83 }, { 0x0E, 0xB6 }, { 0x1C, 0x18 }, { 0x2A, 0x22 }, { 0x38, 0x09 },
        { 0x46, 0xC7 }, { 0x55, 0x20 }, { 0x62, 0x8B }, { 0x70, 0x11 }, { 0x7F, 0x54 },
    }
};

SOOVPA<10> IDirect3DDevice8_DrawIndexedVerticesUP_1_0_4134 =
{
    0, 10, -1, 0,
    {
        { 0x00, 0x55 }, { 0x0A, 0x3D }, { 0x1C, 0x47 }, { 0x29, 0x00 }, { 0x38, 0xC0 },
        { 0x46, 0x44 }, { 0x54, 0x4D }, { 0x62, 0x89 }, { 0x70, 0x45 }, { 0x7F, 0x00 },
    }
};

#ifdef _DEBUG_TRACE
#define D3D8_4134_TRACE(name) , #name
#else
#define D3D8_4134_TRACE(name)
#endif

// ******************************************************************
// * D3D8_1_0_4134
// ******************************************************************
OOVPATable D3D8_1_0_4134[] =
{
    // IDirect3D8::CreateDevice (* unchanged since 1.0.3925 *)
    {
        (OOVPA*)&IDirect3D8_CreateDevice_1_0_3925,

        XTL::EmuIDirect3D8_CreateDevice,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3D8_CreateDevice" 
        #endif
    },
    // IDirect3DDevice8::SetRenderState_TexCoordIndex
    {
        (OOVPA*)&IDirect3DDevice8_SetTextureState_TexCoordIndex_1_0_4134,

        XTL::EmuIDirect3DDevice8_SetTextureState_TexCoordIndex,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_SetTextureState_TexCoordIndex" 
        #endif
    },
    // IDirect3DDevice8::SetRenderState_CullMode
    {
        (OOVPA*)&IDirect3DDevice8_SetRenderState_CullMode_1_0_4134,

        XTL::EmuIDirect3DDevice8_SetRenderState_CullMode,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_SetRenderState_CullMode" 
        #endif
    },
    // IDirect3DDevice8::SetTransform
    {
        (OOVPA*)&IDirect3DDevice8_SetTransform_1_0_4134,

        XTL::EmuIDirect3DDevice8_SetTransform,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_SetTransform" 
        #endif
    },
    // IDirect3DDevice8::SetRenderState_FogColor
    {
        (OOVPA*)&IDirect3DDevice8_SetRenderState_FogColor_1_0_4134,

        XTL::EmuIDirect3DDevice8_SetRenderState_FogColor,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_SetRenderState_FogColor" 
        #endif
    },
    // IDirect3DDevice8::Swap
    {
        (OOVPA*)&IDirect3DDevice8_Swap_1_0_4134,

        XTL::EmuIDirect3DDevice8_Swap,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_Swap" 
        #endif
    },
    // IDirect3DDevice8::Clear
    {
        (OOVPA*)&IDirect3DDevice8_Clear_1_0_4134,

        XTL::EmuIDirect3DDevice8_Clear,

        #ifdef _DEBUG_TRACE
        "EmuIDirect3DDevice8_Clear" 
        #endif
    },
    { (OOVPA*)&IDirect3DDevice8_SetGammaRamp_1_0_4134, XTL::EmuIDirect3DDevice8_SetGammaRamp D3D8_4134_TRACE(EmuIDirect3DDevice8_SetGammaRamp) },
    { (OOVPA*)&IDirect3DDevice8_GetGammaRamp_1_0_4134, XTL::EmuIDirect3DDevice8_GetGammaRamp D3D8_4134_TRACE(EmuIDirect3DDevice8_GetGammaRamp) },
    { (OOVPA*)&IDirect3DDevice8_CreateTexture_1_0_3925, XTL::EmuIDirect3DDevice8_CreateTexture D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateTexture) },
    { (OOVPA*)&IDirect3DDevice8_CreateVolumeTexture_1_0_3911, XTL::EmuIDirect3DDevice8_CreateVolumeTexture D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateVolumeTexture) },
    { (OOVPA*)&IDirect3DDevice8_GetTransform_1_0_4361, XTL::EmuIDirect3DDevice8_GetTransform D3D8_4134_TRACE(EmuIDirect3DDevice8_GetTransform) },
    { (OOVPA*)&IDirect3DDevice8_SetMaterial_1_0_4361, XTL::EmuIDirect3DDevice8_SetMaterial D3D8_4134_TRACE(EmuIDirect3DDevice8_SetMaterial) },
    { (OOVPA*)&IDirect3DDevice8_AddRef_1_0_4134, XTL::EmuIDirect3DDevice8_AddRef D3D8_4134_TRACE(EmuIDirect3DDevice8_AddRef) },
    { (OOVPA*)&IDirect3DDevice8_Release_1_0_4134, XTL::EmuIDirect3DDevice8_Release D3D8_4134_TRACE(EmuIDirect3DDevice8_Release) },
    { (OOVPA*)&IDirect3DDevice8_SetVerticalBlankCallback_1_0_4134, XTL::EmuIDirect3DDevice8_SetVerticalBlankCallback D3D8_4134_TRACE(EmuIDirect3DDevice8_SetVerticalBlankCallback) },
    { (OOVPA*)&IDirect3DDevice8_BlockUntilVerticalBlank_1_0_4134, XTL::EmuIDirect3DDevice8_BlockUntilVerticalBlank D3D8_4134_TRACE(EmuIDirect3DDevice8_BlockUntilVerticalBlank) },
    { (OOVPA*)&IDirect3DDevice8_GetTile_1_0_5344, XTL::EmuIDirect3DDevice8_GetTile D3D8_4134_TRACE(EmuIDirect3DDevice8_GetTile) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderTarget_1_0_4134, XTL::EmuIDirect3DDevice8_SetRenderTarget D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderTarget) },
    { (OOVPA*)&IDirect3DDevice8_GetBackBuffer_1_0_4361, XTL::EmuIDirect3DDevice8_GetBackBuffer D3D8_4134_TRACE(EmuIDirect3DDevice8_GetBackBuffer) },
    { (OOVPA*)&IDirect3DDevice8_GetRasterStatus_1_0_4134, XTL::EmuIDirect3DDevice8_GetRasterStatus D3D8_4134_TRACE(EmuIDirect3DDevice8_GetRasterStatus) },
    { (OOVPA*)&IDirect3DDevice8_CopyRects_1_0_4361, XTL::EmuIDirect3DDevice8_CopyRects D3D8_4134_TRACE(EmuIDirect3DDevice8_CopyRects) },
    { (OOVPA*)&IDirect3DDevice8_GetDepthStencilSurface_1_0_4361, XTL::EmuIDirect3DDevice8_GetDepthStencilSurface D3D8_4134_TRACE(EmuIDirect3DDevice8_GetDepthStencilSurface) },
    { (OOVPA*)&IDirect3DDevice8_SetViewport_1_0_5233, XTL::EmuIDirect3DDevice8_SetViewport D3D8_4134_TRACE(EmuIDirect3DDevice8_SetViewport) },
    { (OOVPA*)&IDirect3DDevice8_SetLight_1_0_4361, XTL::EmuIDirect3DDevice8_SetLight D3D8_4134_TRACE(EmuIDirect3DDevice8_SetLight) },
    { (OOVPA*)&IDirect3DDevice8_LightEnable_1_0_4361, XTL::EmuIDirect3DDevice8_LightEnable D3D8_4134_TRACE(EmuIDirect3DDevice8_LightEnable) },
    { (OOVPA*)&IDirect3DDevice8_GetTexture_1_0_4134, XTL::EmuIDirect3DDevice8_GetTexture D3D8_4134_TRACE(EmuIDirect3DDevice8_GetTexture) },
    { (OOVPA*)&IDirect3DDevice8_SetTexture_1_0_4361, XTL::EmuIDirect3DDevice8_SetTexture D3D8_4134_TRACE(EmuIDirect3DDevice8_SetTexture) },
    { (OOVPA*)&IDirect3DDevice8_SetIndices_1_0_4361, XTL::EmuIDirect3DDevice8_SetIndices D3D8_4134_TRACE(EmuIDirect3DDevice8_SetIndices) },
    { (OOVPA*)&IDirect3DDevice8_SetTileNoWait_1_0_4134, XTL::EmuIDirect3DDevice8_SetTileNoWait D3D8_4134_TRACE(EmuIDirect3DDevice8_SetTileNoWait) },
    { (OOVPA*)&IDirect3DTexture8_GetSurfaceLevel_1_0_4361, XTL::EmuIDirect3DTexture8_GetSurfaceLevel D3D8_4134_TRACE(EmuIDirect3DTexture8_GetSurfaceLevel) },
    { (OOVPA*)&IDirect3DTexture8_LockRect_1_0_3925, XTL::EmuIDirect3DTexture8_LockRect D3D8_4134_TRACE(EmuIDirect3DTexture8_LockRect) },
    { (OOVPA*)&IDirect3DSurface8_GetDesc_1_0_4361, XTL::EmuIDirect3DSurface8_GetDesc D3D8_4134_TRACE(EmuIDirect3DSurface8_GetDesc) },
    { (OOVPA*)&IDirect3DSurface8_LockRect_1_0_4361, XTL::EmuIDirect3DSurface8_LockRect D3D8_4134_TRACE(EmuIDirect3DSurface8_LockRect) },
    { (OOVPA*)&IDirect3DDevice8_CreateImageSurface_1_0_4361, XTL::EmuIDirect3DDevice8_CreateImageSurface D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateImageSurface) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_MultiSampleMode_1_0_4134, XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleMode D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_MultiSampleMode) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode_1_0_4134, XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_MultiSampleRenderTargetMode) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_PSTextureModes_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_PSTextureModes D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_PSTextureModes) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_Simple_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_Simple D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_Simple) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_EdgeAntiAlias_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_EdgeAntiAlias D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_EdgeAntiAlias) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_ShadowFunc_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_ShadowFunc D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_ShadowFunc) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_FrontFace_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_FrontFace D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_FrontFace) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_NormalizeNormals_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_NormalizeNormals D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_NormalizeNormals) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_TextureFactor_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_TextureFactor D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_TextureFactor) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_LineWidth_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_LineWidth D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_LineWidth) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_Dxt1NoiseEnable_1_0_4134, XTL::EmuIDirect3DDevice8_SetRenderState_Dxt1NoiseEnable D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_Dxt1NoiseEnable) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_ZBias_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_ZBias D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_ZBias) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_LogicOp_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_LogicOp D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_LogicOp) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_FillMode_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_FillMode D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_FillMode) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_BackFillMode_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_BackFillMode D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_BackFillMode) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_TwoSidedLighting_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_TwoSidedLighting D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_TwoSidedLighting) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_VertexBlend_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_VertexBlend D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_VertexBlend) },
    { (OOVPA*)&IDirect3DDevice8_SetTextureState_BumpEnv_1_0_4627, XTL::EmuIDirect3DDevice8_SetTextureState_BumpEnv D3D8_4134_TRACE(EmuIDirect3DDevice8_SetTextureState_BumpEnv) },
    { (OOVPA*)&IDirect3DDevice8_SetTextureState_BorderColor_1_0_4627, XTL::EmuIDirect3DDevice8_SetTextureState_BorderColor D3D8_4134_TRACE(EmuIDirect3DDevice8_SetTextureState_BorderColor) },
    { (OOVPA*)&IDirect3DDevice8_SetTextureState_ColorKeyColor_1_0_4627, XTL::EmuIDirect3DDevice8_SetTextureState_ColorKeyColor D3D8_4134_TRACE(EmuIDirect3DDevice8_SetTextureState_ColorKeyColor) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_ZEnable_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_ZEnable D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_ZEnable) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_StencilEnable_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_StencilEnable D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_StencilEnable) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_StencilFail_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_StencilFail D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_StencilFail) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_YuvEnable_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_YuvEnable D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_YuvEnable) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_CullControl_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_CullControl D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_CullControl), OOVPA_FLAG_PATCH_ALL },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_RopControl_1_0_4627, XTL::EmuIDirect3DDevice8_SetRenderState_CullControl D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_CullControl), OOVPA_FLAG_PATCH_ALL },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_MultiSampleAntiAlias_1_0_4361, XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleAntiAlias D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_MultiSampleAntiAlias) },
    { (OOVPA*)&IDirect3DDevice8_SetRenderState_MultiSampleMask_1_0_4134, XTL::EmuIDirect3DDevice8_SetRenderState_MultiSampleMask D3D8_4134_TRACE(EmuIDirect3DDevice8_SetRenderState_MultiSampleMask) },
    { (OOVPA*)&IDirect3DDevice8_CreateVertexShader_1_0_4361, XTL::EmuIDirect3DDevice8_CreateVertexShader D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateVertexShader) },
    { (OOVPA*)&IDirect3DDevice8_SetStreamSource_1_0_4361, XTL::EmuIDirect3DDevice8_SetStreamSource D3D8_4134_TRACE(EmuIDirect3DDevice8_SetStreamSource) },
    { (OOVPA*)&IDirect3DDevice8_SetShaderConstantMode_1_0_4134, XTL::EmuIDirect3DDevice8_SetShaderConstantMode D3D8_4134_TRACE(EmuIDirect3DDevice8_SetShaderConstantMode) },
    { (OOVPA*)&IDirect3DDevice8_DeleteVertexShader_1_0_4627, XTL::EmuIDirect3DDevice8_DeleteVertexShader D3D8_4134_TRACE(EmuIDirect3DDevice8_DeleteVertexShader) },
    { (OOVPA*)&IDirect3DDevice8_SetVertexShader_1_0_4361, XTL::EmuIDirect3DDevice8_SetVertexShader D3D8_4134_TRACE(EmuIDirect3DDevice8_SetVertexShader) },
    { (OOVPA*)&IDirect3DDevice8_SetVertexShaderConstant_1_0_4361, XTL::EmuIDirect3DDevice8_SetVertexShaderConstant D3D8_4134_TRACE(EmuIDirect3DDevice8_SetVertexShaderConstant) },
    { (OOVPA*)&IDirect3DResource8_AddRef_1_0_3925, XTL::EmuIDirect3DResource8_AddRef D3D8_4134_TRACE(EmuIDirect3DResource8_AddRef) },
    { (OOVPA*)&IDirect3DResource8_Release_1_0_3925, XTL::EmuIDirect3DResource8_Release D3D8_4134_TRACE(EmuIDirect3DResource8_Release) },
    { (OOVPA*)&IDirect3DResource8_Register_1_0_3925, XTL::EmuIDirect3DResource8_Register D3D8_4134_TRACE(EmuIDirect3DResource8_Register) },
    { (OOVPA*)&Get2DSurfaceDesc_1_0_4134, XTL::EmuGet2DSurfaceDesc D3D8_4134_TRACE(EmuGet2DSurfaceDesc) },
    { (OOVPA*)&IDirect3DVolumeTexture8_LockBox_1_0_3925, XTL::EmuIDirect3DVolumeTexture8_LockBox D3D8_4134_TRACE(EmuIDirect3DVolumeTexture8_LockBox) },
    { (OOVPA*)&IDirect3DDevice8_DrawVerticesUP_1_0_4361, XTL::EmuIDirect3DDevice8_DrawVerticesUP D3D8_4134_TRACE(EmuIDirect3DDevice8_DrawVerticesUP) },
    { (OOVPA*)&IDirect3DDevice8_DrawIndexedVerticesUP_1_0_4134, XTL::EmuIDirect3DDevice8_DrawIndexedVerticesUP D3D8_4134_TRACE(EmuIDirect3DDevice8_DrawIndexedVerticesUP) },
    { (OOVPA*)&IDirect3DDevice8_DrawVertices_1_0_4361, XTL::EmuIDirect3DDevice8_DrawVertices D3D8_4134_TRACE(EmuIDirect3DDevice8_DrawVertices) },
    { (OOVPA*)&IDirect3DDevice8_DrawIndexedVertices_1_0_4361, XTL::EmuIDirect3DDevice8_DrawIndexedVertices D3D8_4134_TRACE(EmuIDirect3DDevice8_DrawIndexedVertices) },
    { (OOVPA*)&IDirect3DDevice8_SetVertexData2f_1_0_4627, XTL::EmuIDirect3DDevice8_SetVertexData2f D3D8_4134_TRACE(EmuIDirect3DDevice8_SetVertexData2f) },
    { (OOVPA*)&IDirect3DDevice8_SetVertexData4f_1_0_4627, XTL::EmuIDirect3DDevice8_SetVertexData4f D3D8_4134_TRACE(EmuIDirect3DDevice8_SetVertexData4f) },
    { (OOVPA*)&IDirect3DDevice8_Begin_1_0_4627, XTL::EmuIDirect3DDevice8_Begin D3D8_4134_TRACE(EmuIDirect3DDevice8_Begin) },
    { (OOVPA*)&IDirect3DDevice8_End_1_0_4627, XTL::EmuIDirect3DDevice8_End D3D8_4134_TRACE(EmuIDirect3DDevice8_End) },
    { (OOVPA*)&IDirect3DDevice8_CreateIndexBuffer_1_0_3911, XTL::EmuIDirect3DDevice8_CreateIndexBuffer D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateIndexBuffer) },
    { (OOVPA*)&IDirect3DDevice8_CreateVertexBuffer_1_0_3911, XTL::EmuIDirect3DDevice8_CreateVertexBuffer D3D8_4134_TRACE(EmuIDirect3DDevice8_CreateVertexBuffer) },
    { (OOVPA*)&IDirect3DVertexBuffer8_Lock_1_0_4361, XTL::EmuIDirect3DVertexBuffer8_Lock D3D8_4134_TRACE(EmuIDirect3DVertexBuffer8_Lock) },
    { (OOVPA*)&IDirect3DDevice8_CreatePixelShader_1_0_4361, XTL::EmuIDirect3DDevice8_CreatePixelShader D3D8_4134_TRACE(EmuIDirect3DDevice8_CreatePixelShader) },
    { (OOVPA*)&IDirect3DDevice8_DeletePixelShader_1_0_4627, XTL::EmuIDirect3DDevice8_DeletePixelShader D3D8_4134_TRACE(EmuIDirect3DDevice8_DeletePixelShader) },
    { (OOVPA*)&IDirect3DDevice8_SetPixelShader_1_0_4361, XTL::EmuIDirect3DDevice8_SetPixelShader D3D8_4134_TRACE(EmuIDirect3DDevice8_SetPixelShader) },
    { (OOVPA*)&IDirect3DDevice8_SetPixelShaderConstant_1_0_4627, XTL::EmuIDirect3DDevice8_SetPixelShaderConstant D3D8_4134_TRACE(EmuIDirect3DDevice8_SetPixelShaderConstant) },

};

// ******************************************************************
// * D3D8_1_0_4134_SIZE
// ******************************************************************
uint32 D3D8_1_0_4134_SIZE = sizeof(D3D8_1_0_4134);

#undef D3D8_4134_TRACE
