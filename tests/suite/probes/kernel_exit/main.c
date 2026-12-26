// SPDX-License-Identifier: MIT
#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

int main(void)
{
    xt_begin("v1", "kernel_exit");
    HANDLE marker = CreateFile("D:\\bugcheck.test", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    if(marker != INVALID_HANDLE_VALUE)
    {
        CloseHandle(marker);
        KeBugCheck(0x1234);
    }
    xt_check_bool("firmware.request", 1, 1);
    xt_end();
    // Only the emulator's explicit softmod option can return here.
    void (NTAPI *volatile reboot)(FIRMWARE_REENTRY) = HalReturnToFirmware;
    reboot((FIRMWARE_REENTRY)2);
    DbgPrint("xtest: firmware returned\n");
    KeBugCheck(0x5678);
}
