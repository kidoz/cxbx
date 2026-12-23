// SPDX-License-Identifier: MIT
// Kernel 4627 and 5838 agree on the interrupt and tray-eject ABI.
// The SMBus checks use the default console and leave EEPROM contents alone.
#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

static ULONG tray_call_delta(void)
{
    // Keep the stack snapshot in a callee-saved register. Recover ESP even
    // if a bad thunk pops arguments the caller did not pass.
    ULONG delta;
    __asm__ volatile(
        "movl %%esp, %%esi\n\t"
        "call *%1\n\t"
        "movl %%esp, %%eax\n\t"
        "subl %%esi, %%eax\n\t"
        "movl %%esi, %%esp"
        : "=a"(delta)
        : "r"(&HalEnableSecureTrayEject)
        : "esi", "ecx", "edx", "memory", "cc");
    return delta;
}

static void check_read(const char *name, const char *status_name, UCHAR address,
                       UCHAR command, BOOLEAN word, ULONG expected)
{
    ULONG value = 0xDEADBEEFu;
    NTSTATUS status = HalReadSMBusValue(address, command, word, &value);
    xt_check_u32(status_name, 0, status);
    xt_check_u32(name, expected, value);
}

int main(void)
{
    ULONG level, tray = 0, scratch = 0;
    ULONG mismatches = 0;
    KIRQL irql;
    xt_begin("v1", "kernel_hal");
    for(level = 0; level <= 26; ++level)
    {
        irql = 0xA5;
        if(HalGetInterruptVector(level, &irql) != 0x30 + level || irql != 26 - level)
        {
            ++mismatches;
        }
    }
    xt_check_u32("hal.vector.mismatches", 0, mismatches);
    irql = 0xA5;
    xt_check_u32("hal.vector.limit", 0, HalGetInterruptVector(27, &irql));
    xt_check_u32("hal.vector.wrap", 0, HalGetInterruptVector(0xFFFFFFFFu, &irql));
    xt_check_u32("hal.vector.irql_preserved", 0xA5, irql);
    xt_check_u32("hal.tray.stack_delta", 0, tray_call_delta());
    xt_check_u32("hal.tray.status", 0, HalReadSMCTrayState(&tray, NULL));
    check_read("hal.smc.tray", "hal.smc.tray.status", 0x21, 3, FALSE, tray);
    check_read("hal.smc.av", "hal.smc.av.status", 0x20, 4, FALSE, HalBootSMCVideoMode);
    NTSTATUS saved = HalReadSMBusValue(0x21, 0x1B, FALSE, &scratch);
    xt_check_u32("hal.smc.save", 0, saved);
    if(saved == 0)
    {
        xt_check_u32("hal.smc.write", 0, HalWriteSMCScratchRegister(0x10));
        check_read("hal.smc.scratch", "hal.smc.scratch.status", 0x21, 0x1B, FALSE, 0x10);
        xt_check_u32("hal.smc.restore", 0, HalWriteSMBusValue(0x20, 0x1B, FALSE, scratch));
        check_read("hal.smc.restored", "hal.smc.restored.status", 0x21, 0x1B, FALSE, scratch);
    }
    check_read("hal.eeprom.language", "hal.eeprom.language.status", 0xA9, 0x90, FALSE, 1);
    check_read("hal.eeprom.video", "hal.eeprom.video.status", 0xA8, 0x58, TRUE, 0x0100);
    xt_check_u32("hal.bus.absent", 0xC0000185u, HalReadSMBusValue(0x45, 0, FALSE, &scratch));
    return xt_end();
}
