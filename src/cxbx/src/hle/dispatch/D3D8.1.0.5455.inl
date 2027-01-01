// D3D8 5455 entries absent from the shared 5558 registration table.

SOOVPA<13> IDirect3DDevice8_SetFlickerFilter_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x8B }, { 0x01, 0x0D }, { 0x10, 0x24 },
        { 0x11, 0x08 }, { 0x12, 0x74 }, { 0x15, 0x35 },
        { 0x1D, 0x80 }, { 0x20, 0x00 }, { 0x25, 0x6A },
        { 0x29, 0x15 }, { 0x37, 0x00 }, { 0x39, 0x35 },
        { 0x41, 0x00 }
    }
};

SOOVPA<13> IDirect3DDevice8_SetSoftDisplayFilter_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x8B }, { 0x01, 0x0D }, { 0x10, 0x24 },
        { 0x14, 0x8B }, { 0x1D, 0xF6 }, { 0x21, 0x3B },
        { 0x28, 0x18 }, { 0x2E, 0x6A }, { 0x32, 0x15 },
        { 0x3C, 0x95 }, { 0x3F, 0x05 }, { 0x48, 0xA3 },
        { 0x50, 0x00 }
    }
};

SOOVPA<13> IDirect3DDevice8_GetDisplayMode_1_0_5455 =
{
    0, 13, -1, 0,
    {
        { 0x00, 0x56 }, { 0x10, 0x85 }, { 0x20, 0x00 },
        { 0x30, 0x0C }, { 0x40, 0x0F }, { 0x50, 0xC1 },
        { 0x60, 0x00 }, { 0x6F, 0xF9 }, { 0x80, 0x1C },
        { 0x8E, 0x25 }, { 0xA0, 0x8B }, { 0xB0, 0x8E },
        { 0xC0, 0x00 }
    }
};

OOVPATable D3D8_1_0_5455[] =
{
    {
        (OOVPA*)&IDirect3DDevice8_GetDisplayMode_1_0_5455,
        XTL::EmuIDirect3DDevice8_GetDisplayMode,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirect3DDevice8_GetDisplayMode"
        #endif
    },
    {
        (OOVPA*)&IDirect3DDevice8_SetFlickerFilter_1_0_5455,
        XTL::EmuIDirect3DDevice8_SetFlickerFilter,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirect3DDevice8_SetFlickerFilter"
        #endif
    },
    {
        (OOVPA*)&IDirect3DDevice8_SetSoftDisplayFilter_1_0_5455,
        XTL::EmuIDirect3DDevice8_SetSoftDisplayFilter,
        #ifdef _DEBUG_TRACE
        "XTL::EmuIDirect3DDevice8_SetSoftDisplayFilter"
        #endif
    },
};

uint32 D3D8_1_0_5455_SIZE = sizeof(D3D8_1_0_5455);
