#include "xdk_xtrace.h"

namespace D3D
{
void WINAPI SetTileNoWait(DWORD Index, CONST D3DTILE* pTile);
}

void __cdecl main()
{
    xt_begin("d3d_tile");

    const int hooked = xt_is_hle_patched((const void*)&D3D::SetTileNoWait);
    xt_chk("tile.nested_setter_hle", 1, hooked);
    xt_chk("tile.getter_hle", 1, xt_is_hle_patched((const void*)D3DDevice_GetTile));
    if(!hooked)
    {
        xt_end_and_exit();
    }

    const int busyHooked = xt_is_hle_patched((const void*)D3DDevice_IsBusy);
    xt_chk("tile.device_is_busy_hle", 1, busyHooked);
    if(!busyHooked)
    {
        xt_end_and_exit();
    }
    xt_chk("tile.device_idle", FALSE, D3DDevice_IsBusy());

    D3DTILE input;
    D3DTILE output;
    ZeroMemory(&input, sizeof(input));
    ZeroMemory(&output, sizeof(output));
    input.Flags = 0x12345678;
    input.pMemory = (void*)0x12345000;
    input.Size = 0x10000;
    input.Pitch = 0x200;
    input.ZStartTag = 0x11;
    input.ZOffset = 0x22;

    D3DDevice_SetTile(2, &input);
    D3DDevice_GetTile(2, &output);
    xt_chk("tile.roundtrip", 1, memcmp(&input, &output, sizeof(input)) == 0);

    xt_end_and_exit();
}
