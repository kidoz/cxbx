// SPDX-License-Identifier: MIT
#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

#define PAGE 4096
static unsigned char pages[6][PAGE] __attribute__((aligned(PAGE)));
static unsigned char contiguous[3][PAGE];
_Static_assert(sizeof(FILE_SEGMENT_ELEMENT) == 4, "Xbox segment stride");

int main(void)
{
    xt_begin("v1", "fileio_segments");
    const char* path = "D:\\xtest_segments.bin";
    HANDLE file = CreateFile(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    xt_check_bool("file.open", 1, file != INVALID_HANDLE_VALUE);
    if(file == INVALID_HANDLE_VALUE)
    {
        return xt_end();
    }
    FILE_SEGMENT_ELEMENT segments[3];
    memset(pages, 0xa5, sizeof(pages));
    for(unsigned i = 0; i < 3; ++i)
    {
        segments[i].Buffer = pages[2 * i];
        memset(pages[2 * i], 10 + i, PAGE);
    }
    LARGE_INTEGER offset = { 0 };
    IO_STATUS_BLOCK io = { 0 };
    NtWriteFileGather(file, NULL, NULL, NULL, &io, segments, sizeof(contiguous), &offset);
    xt_check_bool("gather.count", 1, io.Status == 0 && io.Information == sizeof(contiguous));
    NTSTATUS status = NtReadFile(file, NULL, NULL, NULL, &io, contiguous, sizeof(contiguous), &offset);
    BOOL match = status == 0;
    for(unsigned i = 0; i < 3; ++i)
    {
        match &= memcmp(contiguous[i], pages[2 * i], PAGE) == 0;
        memset(contiguous[i], 20 + i, PAGE);
    }
    xt_check_bool("gather.pages", 1, match);
    NtWriteFile(file, NULL, NULL, NULL, &io, contiguous, sizeof(contiguous), &offset);
    HANDLE event = CreateEvent(NULL, FALSE, FALSE, NULL);
    status = NtReadFileScatter(file, event, NULL, NULL, &io, segments, sizeof(contiguous), &offset);
    xt_check_bool("scatter.event", 1, WaitForSingleObject(event, 1000) == WAIT_OBJECT_0);
    xt_check_bool("scatter.count", 1, NT_SUCCESS(status) && io.Status == 0 && io.Information == sizeof(contiguous));
    match = TRUE;
    for(unsigned i = 0; i < 3; ++i)
    {
        match &= memcmp(contiguous[i], pages[2 * i], PAGE) == 0;
        for(unsigned j = 0; j < PAGE; ++j)
        {
            match &= pages[2 * i + 1][j] == 0xa5;
        }
    }
    xt_check_bool("scatter.pages_and_guards", 1, match);
    offset.QuadPart = PAGE + 9;
    memset(pages, 0xcc, sizeof(pages));
    status = NtReadFileScatter(file, NULL, NULL, NULL, &io, segments, sizeof(contiguous), &offset);
    xt_check_bool("scatter.short", 1, status == 0 && io.Information == 2 * PAGE - 9 &&
                                      pages[2][PAGE - 10] == 22 && pages[2][PAGE - 9] == 0xcc);
    CloseHandle(event);
    CloseHandle(file);
    DeleteFile(path);
    return xt_end();
}
