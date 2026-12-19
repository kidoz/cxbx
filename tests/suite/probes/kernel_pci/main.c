// SPDX-License-Identifier: MIT
//
// kernel_pci - kernel HLE conformance for HalReadWritePCISpace (kernel
// ordinal 46): the PCI configuration space a title sees on a booted console,
// read through the slot numbering, access widths and register wrap of the
// retail kernel.
//
// Expected values are what the hardware holds, not what the emulator returns.
// Each one comes from one of:
//   R  a register the retail kernel's boot init table writes
//   K  the kernel 1.1 state, as observed on hardware by the FlashBIOS notes
//   X  an identification or routing constant of the chipset (xemu's model)
// No check was measured on hardware for this probe.

#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

// PCI_SLOT_NUMBER: bits 4:0 the device, bits 7:5 the function.
#define SLOT(dev, fn) ((ULONG)((dev) | ((fn) << 5)))

static DWORD pci_dword(ULONG bus, ULONG slot, ULONG reg)
{
    DWORD v = 0;
    HalReadWritePCISpace(bus, slot, reg, &v, 4, FALSE);
    return v;
}

static DWORD pci_byte(ULONG bus, ULONG slot, ULONG reg)
{
    BYTE b = 0;
    HalReadWritePCISpace(bus, slot, reg, &b, 1, FALSE);
    return (DWORD)b;
}

int main(void)
{
    DWORD v, w;
    BYTE b[8];
    WORD half;

    xt_begin("v1", "kernel_pci");
    xt_note("v1: boot-time PCI configuration space through HalReadWritePCISpace");

    // --- host bridge 0:0.0: identity and the top of RAM ----------------------
    xt_check_u32("pci.hostbridge.id", 0x02A510DEu, pci_dword(0, SLOT(0, 0), 0x00)); // X
    xt_check_u32("pci.hostbridge.ram_top", 0x03FFFFFFu, pci_dword(0, SLOT(0, 0), 0x84)); // R: 64 MiB

    // --- host bridge function 0:0.3: the clock register nxdk's pbkit reads ---
    // Slot 0x60 names device 0, function 3. The low byte is the divisor and
    // the next one the multiplier of the CPU clock.
    xt_check_u32("pci.hostbridge3.clock", 0x01230801u, pci_dword(0, SLOT(0, 3), 0x6C)); // R

    // --- MCPX ISA bridge 0:1.0 and SMBus 0:1.1 -------------------------------
    xt_check_u32("pci.mcpx.id", 0x01B210DEu, pci_dword(0, SLOT(1, 0), 0x00)); // X
    xt_check_u32("pci.mcpx.irq_route", 0x0E065491u, pci_dword(0, SLOT(1, 0), 0x6C)); // X: a nibble per device
    xt_check_u32("pci.smbus.bar0", 0x0000C001u, pci_dword(0, SLOT(1, 1), 0x14)); // R: I/O ports from C000h

    // --- the MCPX devices a title maps by their BARs -------------------------
    xt_check_u32("pci.usb0.bar0", 0xFED00000u, pci_dword(0, SLOT(2, 0), 0x10)); // K
    xt_check_u32("pci.usb1.bar0", 0xFED08000u, pci_dword(0, SLOT(3, 0), 0x10)); // K
    xt_check_u32("pci.nvnet.bar0", 0xFEF00000u, pci_dword(0, SLOT(4, 0), 0x10)); // K
    xt_check_u32("pci.apu.bar0", 0xFE800000u, pci_dword(0, SLOT(5, 0), 0x10)); // K
    xt_check_u32("pci.aci.bar2", 0xFEC00000u, pci_dword(0, SLOT(6, 0), 0x18)); // K

    // --- interrupt lines: one per device, as the MCPX steers them -----------
    xt_check_u32("pci.usb0.int_line", 1u, pci_byte(0, SLOT(2, 0), 0x3C)); // K
    xt_check_u32("pci.usb1.int_line", 9u, pci_byte(0, SLOT(3, 0), 0x3C)); // K
    xt_check_u32("pci.apu.int_line", 5u, pci_byte(0, SLOT(5, 0), 0x3C)); // K

    // --- AGP bridge 0:30.0 and the NV2A behind it on bus 1 -------------------
    xt_check_u32("pci.agp.buses", 0x00010100u, pci_dword(0, SLOT(30, 0), 0x18)); // R: 0 -> 1 -> 1
    xt_check_u32("pci.nv2a.id", 0x02A010DEu, pci_dword(1, SLOT(0, 0), 0x00)); // X
    xt_check_u32("pci.nv2a.bar0", 0xFD000000u, pci_dword(1, SLOT(0, 0), 0x10)); // R: the register aperture
    xt_check_u32("pci.nv2a.int_line", 3u, pci_byte(1, SLOT(0, 0), 0x3C)); // X

    // --- a function that is not there reads as all ones ----------------------
    xt_check_u32("pci.absent.ones", 0xFFFFFFFFu, pci_dword(0, SLOT(0, 2), 0x00));

    // --- byte and word accesses land on the byte the register number names ---
    xt_check_u32("pci.lane.byte3", 0xFDu, pci_byte(1, SLOT(0, 0), 0x13));
    half = 0;
    HalReadWritePCISpace(1, SLOT(0, 0), 0x12, &half, 2, FALSE);
    xt_check_u32("pci.lane.word2", 0xFD00u, (DWORD)half);

    // --- a transfer of any length moves bytes in order -----------------------
    memset(b, 0xAA, sizeof(b));
    HalReadWritePCISpace(1, SLOT(0, 0), 0x10, b, 5, FALSE);
    xt_check("pci.odd_length",
             b[0] == 0x00 && b[1] == 0x00 && b[2] == 0x00 && b[3] == 0xFD &&
                 b[4] == 0x00 && b[5] == 0xAA,
             "bytes=%02X %02X %02X %02X %02X beyond=%02X",
             b[0], b[1], b[2], b[3], b[4], b[5]);

    // --- the register number wraps at 100h ------------------------------------
    xt_check_u32("pci.register_wrap", 0x02A010DEu, pci_dword(1, SLOT(0, 0), 0x100));

    // --- writes stick where the register is writable, and not on identity ----
    v = 0x11223344u;
    HalReadWritePCISpace(1, SLOT(0, 0), 0x80, &v, 4, TRUE);
    xt_check_u32("pci.write.readback", 0x11223344u, pci_dword(1, SLOT(0, 0), 0x80));

    v = 0xFFFFFFFFu;
    HalReadWritePCISpace(1, SLOT(0, 0), 0x00, &v, 4, TRUE);
    xt_check_u32("pci.id.read_only", 0x02A010DEu, pci_dword(1, SLOT(0, 0), 0x00));

    // --- a buffer the kernel cannot use is refused, not faulted --------------
    HalReadWritePCISpace(1, SLOT(0, 0), 0x10, NULL, 4, FALSE);
    xt_check_u32("pci.null_buffer.survives", 0xFD000000u, pci_dword(1, SLOT(0, 0), 0x10));

    w = 0x55AA55AAu;
    HalReadWritePCISpace(1, SLOT(0, 0), 0x10, &w, 0, FALSE);
    xt_check_u32("pci.zero_length.untouched", 0x55AA55AAu, w);

    return xt_end();
}
