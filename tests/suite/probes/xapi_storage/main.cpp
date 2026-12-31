// XAPI 5849 timing and utility-drive regression coverage.

#include "xdk_xtrace.h"

void __cdecl main()
{
    xt_begin("xapi_storage");

    const int counter_patched =
        xt_is_hle_patched((const void*)QueryPerformanceCounter);
    const int frequency_patched =
        xt_is_hle_patched((const void*)QueryPerformanceFrequency);
    const int mount_patched =
        xt_is_hle_patched((const void*)XMountUtilityDrive);
    xt_chk("xapi.counter_hle", 1, counter_patched);
    xt_chk("xapi.frequency_hle", 1, frequency_patched);
    xt_chk("xapi.mount_utility_hle", 1, mount_patched);
    if(!counter_patched || !frequency_patched || !mount_patched)
    {
        xt_emit("NOTE XAPI 1.0.5849 timing/storage entry points are not HLE-patched");
        xt_end_and_exit();
    }

    LARGE_INTEGER frequency;
    LARGE_INTEGER before;
    LARGE_INTEGER after;
    ZeroMemory(&frequency, sizeof(frequency));
    ZeroMemory(&before, sizeof(before));
    ZeroMemory(&after, sizeof(after));
    xt_chk("xapi.frequency_ok", 1,
           QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0);
    QueryPerformanceCounter(&before);
    QueryPerformanceCounter(&after);
    xt_chk("xapi.counter_monotonic", 1, after.QuadPart >= before.QuadPart);
    xt_chk("xapi.mount_utility_ok", 1, XMountUtilityDrive(FALSE));

    const char* path = "Z:\\xapi_probe.tmp";
    HANDLE file = CreateFile(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    xt_chk("storage.utility_create", 1, file != INVALID_HANDLE_VALUE);
    if(file != INVALID_HANDLE_VALUE)
    {
        const DWORD expected = 0x58495841;
        DWORD actual = 0;
        DWORD transferred = 0;
        const BOOL wrote = WriteFile(file, &expected, sizeof(expected),
                                     &transferred, NULL);
        xt_chk("storage.utility_write", 1,
               wrote && transferred == sizeof(expected));
        SetFilePointer(file, 0, NULL, FILE_BEGIN);
        transferred = 0;
        const BOOL read = ReadFile(file, &actual, sizeof(actual),
                                   &transferred, NULL);
        xt_chk("storage.utility_readback", 1,
               read && transferred == sizeof(actual) && actual == expected);
        CloseHandle(file);
        xt_chk("storage.remount", 1, XMountUtilityDrive(FALSE));
        xt_chk("storage.preserved", 1, GetFileAttributes(path) != 0xFFFFFFFF);
        const char* nested = "Z:\\CACHE\\test.bin";
        file = CreateFile(nested, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        xt_chk("storage.nested_create", 1, file != INVALID_HANDLE_VALUE);
        if(file != INVALID_HANDLE_VALUE)
        {
            CloseHandle(file);
        }
        xt_chk("storage.format", 1, XMountUtilityDrive(TRUE));
        xt_chk("storage.cleared", 1, GetFileAttributes(path) == 0xFFFFFFFF);
        xt_chk("storage.nested_cleared", 1, GetFileAttributes(nested) == 0xFFFFFFFF);
        DWORD attributes = GetFileAttributes("Z:\\CACHE");
        xt_chk("storage.cache_directory", 1, attributes != 0xFFFFFFFF &&
               (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    }

    if(!xt_is_hle_patched((const void*)XMountSecondaryUtilityDrive) ||
       !xt_is_hle_patched((const void*)XSwapUtilityDrives))
    {
        xt_chk("storage.secondary_hooks", 1, 0);
        xt_end_and_exit();
    }
    xt_chk("storage.secondary", 1, XMountSecondaryUtilityDrive());
    const char* scratch = "N:\\secondary.tmp";
    const char* promoted = "Z:\\secondary.tmp";
    xt_chk("storage.fresh_secondary", 0xFFFFFFFF, GetFileAttributes(scratch));
    file = CreateFile(scratch, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    xt_chk("storage.secondary_write", 1, file != INVALID_HANDLE_VALUE);
    if(file != INVALID_HANDLE_VALUE)
    {
        CloseHandle(file);
    }
    xt_chk("storage.separate", 0xFFFFFFFF, GetFileAttributes(promoted));
    xt_chk("storage.swap", 1, XSwapUtilityDrives());
    xt_chk("storage.promoted", 1, GetFileAttributes(promoted) != 0xFFFFFFFF &&
           GetFileAttributes(scratch) == 0xFFFFFFFF);
    xt_chk("storage.swap_back", 1, XSwapUtilityDrives());
    xt_chk("storage.demoted", 1, GetFileAttributes(scratch) != 0xFFFFFFFF &&
           GetFileAttributes(promoted) == 0xFFFFFFFF);
    xt_end_and_exit();
}
