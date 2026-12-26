// SPDX-License-Identifier: MIT
// Use a fresh title data root. A second guest must see the previous value.
#include "xtrace.h"
#include <windows.h>

int main(void)
{
    xt_begin("v1", "save_reload");
    const char* path = "U:\\xtest_progress.dat";
    const DWORD progress = 0x58420002;
    DWORD transferred = 0;
    HANDLE file = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if(file != INVALID_HANDLE_VALUE)
    {
        BOOL written = WriteFile(file, &progress, sizeof(progress), &transferred, NULL);
        xt_check_bool("progress.written", 1, written && transferred == sizeof(progress));
        xt_check_bool("progress.closed", 1, CloseHandle(file));
    }
    else
    {
        file = CreateFile(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        xt_check_bool("progress.open", 1, file != INVALID_HANDLE_VALUE);
        if(file != INVALID_HANDLE_VALUE)
        {
            DWORD value = 0;
            BOOL read = ReadFile(file, &value, sizeof(value), &transferred, NULL);
            xt_check_bool("progress.read", 1, read && transferred == sizeof(value));
            xt_check_u32("progress.restored", progress, value);
            xt_check_bool("progress.closed", 1, CloseHandle(file));
        }
    }
    return xt_end();
}
