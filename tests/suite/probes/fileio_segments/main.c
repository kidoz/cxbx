// SPDX-License-Identifier: MIT
#include "xtrace.h"
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <string.h>

#define PAGE 4096
static unsigned char pages[6][PAGE] __attribute__((aligned(PAGE)));
static unsigned char contiguous[3][PAGE];
_Static_assert(sizeof(FILE_SEGMENT_ELEMENT) == 4, "Xbox segment stride");

static volatile unsigned calls, callback_pcr, transferred;
static IO_STATUS_BLOCK* volatile completed;

static unsigned current_pcr(void)
{
    unsigned pcr;
    __asm__ volatile("movl %%fs:0x1c, %0" : "=r"(pcr));
    return pcr;
}

static void NTAPI completion(DWORD error, DWORD bytes, IO_STATUS_BLOCK* io)
{
    ++calls;
    callback_pcr = current_pcr();
    transferred = error ? 0 : bytes;
    completed = io;
}

static void NTAPI raw_apc(PVOID context, PIO_STATUS_BLOCK io, ULONG reserved)
{
    if(context == &calls && reserved == 0)
    {
        ++calls;
        completed = io;
        callback_pcr = current_pcr();
    }
}

// The first completion submits another write, then enters an alertable wait.
// The next completion must run only after the first callback has returned.
struct completion_chain
{
    HANDLE file, event, signal;
    FILE_SEGMENT_ELEMENT* segments;
    IO_STATUS_BLOCK second;
    LARGE_INTEGER offset;
    volatile unsigned count;
    volatile BOOL active, nested;
};

static void NTAPI chained_apc(PVOID context, PIO_STATUS_BLOCK io, ULONG reserved)
{
    struct completion_chain* chain = context;
    ++chain->count;
    if(chain->active)
    {
        chain->nested = TRUE;
    }
    if(chain->count == 1)
    {
        chain->active = TRUE;
        NtWriteFileGather(chain->file, NULL, chained_apc, chain, &chain->second,
                          chain->segments, sizeof(contiguous), &chain->offset);
        // Each alertable poll must defer the queued I/O APC until this one
        // returns. Use a separate event so signaling cannot wake the outer wait.
        LARGE_INTEGER zero = { 0 };
        NtSignalAndWaitForSingleObjectEx(chain->signal, chain->event, UserMode, TRUE, &zero);
        NtWaitForSingleObjectEx(chain->event, UserMode, TRUE, &zero);
        LARGE_INTEGER delay = { 0 };
        delay.QuadPart = -100000;
        NtWaitForSingleObject(chain->event, TRUE, &delay);
        chain->active = FALSE;
    }
}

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
    const unsigned pcr = current_pcr();
    offset.QuadPart = 0;
    status = NtReadFileScatter(file, NULL, NtUserIoApcDispatcher, (PVOID)completion,
                               &io, segments, sizeof(contiguous), &offset);
    LARGE_INTEGER timeout = { 0 };
    timeout.QuadPart = -10000000;
    NtWaitForSingleObject(event, TRUE, &timeout);
    xt_check_bool("scatter.completion", 1, NT_SUCCESS(status) && calls == 1 && completed == &io && transferred == sizeof(contiguous));
    xt_check_bool("scatter.fs", 1, callback_pcr == pcr && current_pcr() == pcr);
    completed = NULL;
    callback_pcr = 0;
    status = NtWriteFileGather(file, NULL, raw_apc, (PVOID)&calls, &io, segments, sizeof(contiguous), &offset);
    NtWaitForSingleObject(event, TRUE, &timeout);
    xt_check_bool("gather.raw_apc", 1, NT_SUCCESS(status) && calls == 2 && completed == &io && callback_pcr == pcr && current_pcr() == pcr);
    HANDLE signal = CreateEvent(NULL, FALSE, FALSE, NULL);
    struct completion_chain chain = { file, event, signal, segments };
    status = NtWriteFileGather(file, NULL, chained_apc, &chain, &io, segments, sizeof(contiguous), &offset);
    NtWaitForSingleObject(event, TRUE, &timeout);
    if(chain.count == 1)
    {
        NtWaitForSingleObject(event, TRUE, &timeout);
    }
    xt_check("gather.serial_apcs", NT_SUCCESS(status) && chain.count == 2 && !chain.nested && chain.second.Status == 0 && chain.second.Information == sizeof(contiguous),
             "calls=%u nested=%u", chain.count, chain.nested);
    xt_check_bool("gather.signal_in_apc", 1, WaitForSingleObject(signal, 0) == WAIT_OBJECT_0);
    CloseHandle(signal);
    CloseHandle(event);
    CloseHandle(file);
    DeleteFile(path);
    return xt_end();
}
