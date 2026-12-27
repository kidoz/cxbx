// SPDX-License-Identifier: MIT
#include "win32/guest_entry.h"
#include "emulation_runtime.h"
#include "win32/exception_dispatch.h"
#include "fs_emulation.h"
#include "kernel_lifecycle.h"

#include <cstdio>

namespace cxbx::platform
{
void EnterGuestMain(void (*entry)())
{
    __try
    {
        EmuSwapFS();
        entry();
        EmuSwapFS();
    }
    __except(FilterGuestException(GetExceptionInformation()))
    {
        EmuFsSwapEnsureRole(false);
        printf("Emu: WARNING!! Problem with ExceptionFilter\n");
    }
}

// The guest worker uses the Xbox stack layout. Keep the custom entry and
// exception frame together. A returning worker exits here without relying
// on a host function epilogue after the guest changes the frame pointer.
#pragma warning(push)
#pragma warning(disable : 4731)
void EnterGuestWorker(kernel::GuestThreadStart start)
{
    uint32 StartRoutine = start.entry;
    uint32 StartContext1 = start.first;
    uint32 StartContext2 = start.second;
    void* CallComplete = &&callComplete;

    // ******************************************************************
    // * use the special calling convention
    // ******************************************************************
    __try
    {
        printf("EmuKrnl (0x%X): PCSTProxy entering XBE thread routine 0x%.08X.\n",
               (uint32)GetCurrentThreadId(), StartRoutine);
        fflush(stdout);

        EmuSwapFS(); // Xbox FS

        __asm
        {
            mov         esi, StartRoutine
            mov         eax, CallComplete
            push        StartContext2
            push        StartContext1
            push        eax
            lea         ebp, [esp-4]
            jmp near    esi
        }
    }
    __except(FilterGuestException(GetExceptionInformation()))
    {
        printf("Emu: WARNING!! Problem with ExceptionFilter\n");
    }

callComplete:
    if(EmuIsXboxFS())
    {
        EmuSwapFS();
    }
    printf("EmuKrnl (0x%X): PCSTProxy returned from XBE thread routine.\n", (uint32)GetCurrentThreadId());
    fflush(stdout);
    EmuFinishGuestThread(0);
}
#pragma warning(pop)
} // namespace cxbx::platform
