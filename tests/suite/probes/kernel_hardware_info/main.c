// SPDX-License-Identifier: MIT
//
// kernel_hardware_info - kernel HLE conformance for XboxHardwareInfo (kernel
// ordinal 322): what the retail kernel reports about the console, filled once
// at boot from its own file image, the loader area, the NV2A and the MCPX.
//
// Expected values are what the retail kernel leaves, not what the emulator
// returns. Each one comes from one of:
//   K  the kernel's boot code, the same instructions in the debug 5455 and
//      the retail 5838 kernel
//   R  a retail file or flash image
//   X  the XDK headers or xemu's device model
//   C  a choice: the NV2A register and the MCPX revision were not measured on
//      hardware, and the console is the one the emulator presents
// No check was measured on hardware for this probe.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

int main(void)
{
    XBOX_HARDWARE_INFO copy;
    BYTE revision;
    DWORD flags;

    xt_begin("v1", "kernel_hardware_info");
    xt_note("v1: XboxHardwareInfo as the retail kernel fills it at boot");

    // A title reads the export either as one structure or field by field.
    memcpy(&copy, &XboxHardwareInfo, sizeof(copy));
    flags = copy.Flags;

    // R: the bit the retail kernel's file image starts from.
    xt_check_u32("hw.flags.kernel_file", 0x00000200u, flags & 0x00000200u);
    // K: the loader byte of the 5838 flash header is 90h.
    xt_check_u32("hw.flags.loader_byte_at_least_80", 0x00000010u, flags & 0x00000010u);
    xt_check_u32("hw.flags.loader_byte_90", 0x00000400u, flags & 0x00000400u);
    // K, C: the NV2A model keeps register 101000h at zero.
    xt_check_u32("hw.flags.framebuffer_config", 0x00000040u, flags & 0x00000040u);
    // X: no internal USB hub and no debug kernel.
    xt_check_u32("hw.flags.no_usb_hub", 0x00000000u, flags & 0x00000001u);
    xt_check_u32("hw.flags.not_debug", 0x00000000u, flags & 0x00000002u);
    // Nothing else is set: not arcade, and none of the bits the kernel never sets.
    xt_check_u32("hw.flags", 0x00000650u, flags);

    // X: the low byte of the chip identification the NV2A model returns.
    xt_check_u32("hw.gpu_revision", 0x000000A1u, (DWORD)copy.GpuRevision);

    // X: the revision byte of bus 0, device 1, register 08h.
    xt_check_u32("hw.mcp_revision", 0x000000D1u, (DWORD)copy.McpRevision);

    // K: the kernel stores the PCI revision byte it read, so the two agree.
    revision = 0;
    HalReadWritePCISpace(0, 1, 0x08, &revision, 1, FALSE);
    xt_check_u32("hw.mcp_revision.matches_pci", (DWORD)revision, (DWORD)copy.McpRevision);

    // The export is read as the kernel left it.
    xt_check_u32("hw.reserved", 0x00000000u,
                 (DWORD)copy.reserved[0] | (DWORD)copy.reserved[1]);
    xt_check_u32("hw.stable", flags, XboxHardwareInfo.Flags);

    return xt_end();
}
