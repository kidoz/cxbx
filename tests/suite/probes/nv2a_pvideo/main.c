// SPDX-License-Identifier: MIT
//
// nv2a_pvideo - NV2A PVIDEO (video-port overlay/capture) registers, exercised
// through the 0xFD000000 MMIO aperture. On CXBX these accesses fault and are
// trap-and-emulated into the NV2A model in emulation_runtime.cpp; on an LLE
// target they hit the real GPU model. Self-checking against deterministic
// values.
//
// Configuration registers retain writes. Stopping the overlay must also
// release the active buffers so the caller can reclaim their memory.

#include "xtest.h"
#include <stdint.h>

#define NV2A_BASE  0xFD000000u
#define REG32(off) (*(volatile uint32_t*)(NV2A_BASE + (uint32_t)(off)))

// PMC anchor -- a modeled register, so this confirms the aperture is live and
// the trap-and-emulate path works before we probe PVIDEO.
#define PMC_BOOT_0 0x000000u

// Absolute offsets for overlay slot 0 and the shared control registers.
#define PVIDEO_BUFFER   0x008700u
#define PVIDEO_STOP     0x008704u
#define PVIDEO_BASE     0x008900u
#define PVIDEO_LIMIT    0x008908u
#define PVIDEO_SIZE_IN  0x008928u
#define PVIDEO_POINT_IN 0x008930u
#define PVIDEO_FORMAT   0x008958u

int main(void)
{
    xt_begin("v1", "nv2a_pvideo");
    xt_note("NV2A PVIDEO via 0xFD000000 MMIO");

    // --- PMC_BOOT_0: fixed chip ID (aperture-live canary) --------------------
    // Same anchor as nv2a_pmc: if this passes, the guest -> access-violation
    // -> instruction-decode -> NV2A model path works for this codegen.
    uint32_t boot0 = REG32(PMC_BOOT_0);
    xt_ev("PMC_BOOT_0 = 0x%08lX", (unsigned long)boot0);
    xt_check_u32("nv2a.pmc_boot0", 0x02A000A1u, boot0);

    uint32_t r_size = REG32(PVIDEO_SIZE_IN);
    uint32_t r_point = REG32(PVIDEO_POINT_IN);
    uint32_t r_fmt = REG32(PVIDEO_FORMAT);
    uint32_t r_base = REG32(PVIDEO_BASE);
    uint32_t r_limit = REG32(PVIDEO_LIMIT);
    xt_ev("PVIDEO_SIZE_IN=0x%08lX POINT_IN=0x%08lX FORMAT=0x%08lX",
          (unsigned long)r_size, (unsigned long)r_point, (unsigned long)r_fmt);
    xt_ev("PVIDEO_BASE=0x%08lX LIMIT=0x%08lX",
          (unsigned long)r_base, (unsigned long)r_limit);
    xt_check_u32("nv2a.pvideo_size_in.read_zero", 0u, r_size);
    xt_check_u32("nv2a.pvideo_format.read_zero", 0u, r_fmt);
    xt_check_u32("nv2a.pvideo_base.read_zero", 0u, r_base);
    xt_check_u32("nv2a.pvideo_limit.read_zero", 0u, r_limit);

    // --- PVIDEO: write/readback round-trip (cache-backed, not modeled) ------
    // Volatile source array so the stores compile to register stores
    // (mov [mem],reg) rather than immediate stores, keeping the faulting
    // instruction in the set the MMIO decoder handles (same discipline as
    // nv2a_pmc's RAMIN writes).
    volatile uint32_t pattern[4] = {
        0x01234567u,
        0x89ABCDEFu,
        0x00010001u, // a plausible SIZE/POINT-style packed field
        0x00FF00FFu,
    };

    REG32(PVIDEO_SIZE_IN) = pattern[0];
    REG32(PVIDEO_POINT_IN) = pattern[1];
    REG32(PVIDEO_BASE) = pattern[2];
    REG32(PVIDEO_LIMIT) = pattern[3];

    xt_check_u32("nv2a.pvideo_size_in.roundtrip", pattern[0], REG32(PVIDEO_SIZE_IN));
    xt_check_u32("nv2a.pvideo_point_in.roundtrip", pattern[1], REG32(PVIDEO_POINT_IN));
    xt_check_u32("nv2a.pvideo_base.roundtrip", pattern[2], REG32(PVIDEO_BASE));
    xt_check_u32("nv2a.pvideo_limit.roundtrip", pattern[3], REG32(PVIDEO_LIMIT));

    volatile uint32_t buffers = 0x11u;
    volatile uint32_t keep = 0u;
    volatile uint32_t stop = 1u;
    REG32(PVIDEO_BUFFER) = buffers;
    REG32(PVIDEO_STOP) = keep;
    xt_check_u32("nv2a.pvideo_stop.keep", buffers, REG32(PVIDEO_BUFFER));
    REG32(PVIDEO_STOP) = stop;
    xt_check_u32("nv2a.pvideo_stop.release", 0u, REG32(PVIDEO_BUFFER));
    xt_check_u32("nv2a.pvideo_stop.read_zero", 0u, REG32(PVIDEO_STOP));
    REG32(PVIDEO_BUFFER) = stop;
    xt_check_u32("nv2a.pvideo_buffer.reuse", 1u, REG32(PVIDEO_BUFFER));
    REG32(PVIDEO_STOP) = stop;

    return xt_end();
}
