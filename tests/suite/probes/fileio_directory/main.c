// SPDX-License-Identifier: MIT
#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>
#include <stddef.h>

#define ROOT "D:\\xtest_directory"
static const char* names[] = { "a.dat", "b.dat", "c.dat", "skip.txt", "sub" };

// Require every expected name exactly once, independent of host enumeration order.
static unsigned scan(HANDLE dir, const char* pattern)
{
    ANSI_STRING mask;
    RtlInitAnsiString(&mask, pattern);
    unsigned seen = 0;
    for(unsigned i = 0; i < 8; ++i)
    {
        IO_STATUS_BLOCK io;
        struct
        {
            FILE_DIRECTORY_INFORMATION info;
            char tail[256];
        } row = { 0 };
        NTSTATUS status = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, &row, sizeof(row),
                                               FileDirectoryInformation, i ? NULL : &mask, i == 0);
        if(status == STATUS_NO_MORE_FILES)
            return seen;
        if(!NT_SUCCESS(status) || row.info.FileNameLength > 255)
            return 0;
        unsigned bit = 0;
        for(unsigned j = 0; j < 5; ++j)
            if(strlen(names[j]) == row.info.FileNameLength &&
               memcmp(names[j], row.info.FileName, row.info.FileNameLength) == 0)
                bit = 1u << j;
        if(!bit || (seen & bit))
            return 0;
        seen |= bit;
    }
    return 0;
}

static void enumerate(const char* pattern, unsigned expected, const char* check)
{
    ANSI_STRING path;
    RtlInitAnsiString(&path, ROOT);
    OBJECT_ATTRIBUTES attr;
    InitializeObjectAttributes(&attr, &path, OBJ_CASE_INSENSITIVE, ObDosDevicesDirectory(), NULL);
    HANDLE dir;
    IO_STATUS_BLOCK io;
    NTSTATUS status = NtOpenFile(&dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attr, &io,
                                 FILE_SHARE_READ, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    unsigned first = 0, restart = 0;
    if(NT_SUCCESS(status))
    {
        if(expected == 31)
        {
            unsigned char small[256];
            memset(small, 0x55, sizeof(small));
            status = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, small, 8,
                                          FileDirectoryInformation, NULL, TRUE);
            BOOL bounded = !NT_SUCCESS(status);
            for(unsigned i = 8; i < sizeof(small); ++i)
            {
                bounded &= small[i] == 0x55;
            }
            xt_check_bool("directory.short_buffer", 1, bounded);
        }
        if(expected == 7)
        {
            // All three matching names are five bytes, regardless of enumeration order.
            ANSI_STRING mask;
            RtlInitAnsiString(&mask, pattern);
            const ULONG exact = offsetof(FILE_DIRECTORY_INFORMATION, FileName) + 5;
            unsigned char row[128] __attribute__((aligned(8)));
            memset(row, 0x55, sizeof(row));
            status = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, row, exact,
                                          FileDirectoryInformation, &mask, TRUE);
            xt_check_bool("directory.exact_fit", 1, NT_SUCCESS(status) && io.Information == exact && row[exact - 1] == 't' && row[exact] == 0x55);

            // Leave the second entry pending. Restart must scan all three names.
            status = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, row, exact - 1,
                                          FileDirectoryInformation, NULL, FALSE);
            xt_check_bool("directory.short_before_restart", 1, status == STATUS_BUFFER_TOO_SMALL);
        }
        first = scan(dir, pattern);
        restart = scan(dir, pattern);
        NtClose(dir);
    }
    xt_check(check, first == expected && restart == expected, "expected=%u first=%u restart=%u",
             expected, first, restart);
}

static BOOL query_with_event(void)
{
    ANSI_STRING path, mask;
    RtlInitAnsiString(&path, ROOT);
    RtlInitAnsiString(&mask, "*.txt");
    OBJECT_ATTRIBUTES attr;
    InitializeObjectAttributes(&attr, &path, OBJ_CASE_INSENSITIVE, ObDosDevicesDirectory(), NULL);
    HANDLE dir;
    IO_STATUS_BLOCK io;
    if(!NT_SUCCESS(NtOpenFile(&dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attr, &io,
                              FILE_SHARE_READ, FILE_DIRECTORY_FILE)))
    {
        return FALSE;
    }

    HANDLE event = CreateEvent(NULL, FALSE, FALSE, NULL);
    BOOL passed = FALSE;
    if(event)
    {
        struct
        {
            FILE_DIRECTORY_INFORMATION info;
            char tail[256];
        } row = { 0 };
        NTSTATUS status = NtQueryDirectoryFile(dir, event, NULL, NULL, &io, &row, sizeof(row),
                                               FileDirectoryInformation, &mask, TRUE);
        passed = NT_SUCCESS(status) && WaitForSingleObject(event, 1000) == WAIT_OBJECT_0 &&
                 io.Status == 0 && io.Information == offsetof(FILE_DIRECTORY_INFORMATION, FileName) + 8 &&
                 row.info.FileNameLength == 8 && memcmp(row.info.FileName, "skip.txt", 8) == 0;
        CloseHandle(event);
    }
    NtClose(dir);
    return passed;
}

static void query_retry(void)
{
    ANSI_STRING path, mask;
    RtlInitAnsiString(&path, ROOT);
    RtlInitAnsiString(&mask, "*.txt");
    OBJECT_ATTRIBUTES attr;
    InitializeObjectAttributes(&attr, &path, OBJ_CASE_INSENSITIVE, ObDosDevicesDirectory(), NULL);
    HANDLE dir, duplicate;
    IO_STATUS_BLOCK io;
    if(!NT_SUCCESS(NtOpenFile(&dir, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attr, &io,
                              FILE_SHARE_READ, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT)))
    {
        xt_check_bool("directory.retry_open", 1, 0);
        return;
    }
    // Duplicate before either handle has a cursor. Both must see the same entry.
    if(!NT_SUCCESS(NtDuplicateObject(dir, &duplicate, 2)))
    {
        NtClose(dir);
        xt_check_bool("directory.retry_duplicate", 1, 0);
        return;
    }
    struct
    {
        FILE_DIRECTORY_INFORMATION info;
        char tail[32];
    } row;
    const ULONG exact = offsetof(FILE_DIRECTORY_INFORMATION, FileName) + 8;
    memset(&row, 0x55, sizeof(row));
    NTSTATUS first = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, &row, exact - 1,
                                          FileDirectoryInformation, &mask, TRUE);
    NTSTATUS second = NtQueryDirectoryFile(dir, NULL, NULL, NULL, &io, &row, exact - 1,
                                           FileDirectoryInformation, NULL, FALSE);
    xt_check_bool("directory.repeat_short", 1, first == STATUS_BUFFER_TOO_SMALL && second == STATUS_BUFFER_TOO_SMALL && io.Information == 0 && ((BYTE*)&row)[exact - 1] == 0x55);
    NtClose(dir);
    // Transfer the surviving alias while an entry is pending.
    HANDLE transferred = NULL;
    const ULONG close_source = 1;
    if(!NT_SUCCESS(NtDuplicateObject(duplicate, &transferred, close_source)))
    {
        xt_check_bool("directory.transfer", 1, 0);
        return;
    }
    duplicate = transferred;
    NTSTATUS retry = NtQueryDirectoryFile(duplicate, NULL, NULL, NULL, &io, &row, exact,
                                          FileDirectoryInformation, NULL, FALSE);
    xt_check("directory.retry", NT_SUCCESS(retry) && io.Information == exact && row.info.FileNameLength == 8 && memcmp(row.info.FileName, "skip.txt", 8) == 0 && ((BYTE*)&row)[exact] == 0x55, "status=%x", retry);
    NTSTATUS end = NtQueryDirectoryFile(duplicate, NULL, NULL, NULL, &io, &row, sizeof(row),
                                        FileDirectoryInformation, NULL, FALSE);
    xt_check_bool("directory.retry_once", 1, end == STATUS_NO_MORE_FILES);
    NtClose(duplicate);
}

int main(void)
{
    xt_begin("v1", "fileio_directory");
    BOOL created = CreateDirectory(ROOT, NULL);
    xt_check_bool("directory.create", 1, created);
    if(!created)
        return xt_end();

    const char* files[] = { ROOT "\\a.dat", ROOT "\\b.dat", ROOT "\\c.dat", ROOT "\\skip.txt" };
    BOOL ready = CreateDirectory(ROOT "\\sub", NULL);
    for(unsigned i = 0; i < 4; ++i)
    {
        HANDLE h = CreateFile(files[i], GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        DWORD bytes = 0;
        if(h == INVALID_HANDLE_VALUE || !WriteFile(h, "abc", 3, &bytes, NULL) || bytes != 3)
            ready = FALSE;
        if(h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    xt_check_bool("directory.fixtures", 1, ready);
    enumerate("*", 31, "directory.complete");
    enumerate("*.dat", 7, "directory.filtered");

    xt_check_bool("directory.event", 1, query_with_event());
    query_retry();

    HANDLE src = CreateFile(files[0], GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    HANDLE copy = NULL;
    const ULONG same_access = 2; // DUPLICATE_SAME_ACCESS
    BOOL duplicated = src != INVALID_HANDLE_VALUE && NT_SUCCESS(NtDuplicateObject(src, &copy, same_access));
    xt_check_bool("duplicate.created", 1, duplicated);
    char data[3] = { 0 };
    DWORD n = 0;
    if(src != INVALID_HANDLE_VALUE)
    {
        ReadFile(src, data, 1, &n, NULL);
        CloseHandle(src);
    }
    if(duplicated)
    {
        ReadFile(copy, data + 1, 2, &n, NULL);
        CloseHandle(copy);
    }
    xt_check_bool("duplicate.shared_offset_after_close", 1, memcmp(data, "abc", 3) == 0);
    for(unsigned i = 0; i < 4; ++i)
        DeleteFile(files[i]);
    RemoveDirectory(ROOT "\\sub");
    xt_check_bool("directory.cleanup", 1, RemoveDirectory(ROOT));
    return xt_end();
}
