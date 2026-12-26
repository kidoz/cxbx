#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}
#include <algorithm>
#include <memory>
#include <cstring>
#include <climits>
#include <cstdlib>

namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "io_completion.h"
#include "file_io.h"
#include "file_handles.h"
#include "object_handles.h"
#include "guest_memory_range.h"

void EmuCompleteIoStatus(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information)
{
    if(IoStatusBlock == NULL)
    {
        return;
    }

    IoStatusBlock->u1.Status = Status;
    IoStatusBlock->Information = (xboxkrnl::ULONG_PTR)(::ULONG_PTR)Information;
}

void EmuFinishFileIo(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information,
                     HANDLE Event, PVOID ApcRoutine, PVOID ApcContext)
{
    EmuCompleteIoStatus(IoStatusBlock, Status, Information);
    if(Event != NULL)
    {
        const HANDLE GuestEvent = reinterpret_cast<HANDLE>(
            reinterpret_cast<uintptr_t>(Event) & ~static_cast<uintptr_t>(1));
        EmuSignalGuestEvent(GuestEvent);
    }
    if(ApcRoutine != NULL)
    {
        EmuQueueIoCompletion(ApcRoutine, ApcContext, IoStatusBlock);
    }
}

static NTSTATUS EmuSegmentedFileIo(
    IN bool ReadFromFile,
    IN HANDLE FileHandle,
    IN HANDLE Event OPTIONAL,
    IN PVOID ApcRoutine OPTIONAL,
    IN PVOID ApcContext,
    OUT xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock,
    IN PVOID SegmentArray,
    IN ULONG Length,
    IN PVOID ByteOffset)
{
    constexpr ULONG SegmentSize = 0x1000;
    if(IoStatusBlock == NULL || !EmuIsWritableMemoryRange(IoStatusBlock, sizeof(*IoStatusBlock)))
    {
        return EmuStatusAccessViolation;
    }

    const SIZE_T SegmentCount = (Length / SegmentSize) + ((Length % SegmentSize) != 0 ? 1 : 0);
    std::unique_ptr<PVOID[]> SegmentBuffers;
    std::unique_ptr<BYTE[]> Buffer;
    if(Length != 0)
    {
        if(!EmuIsReadableMemoryRange(SegmentArray, SegmentCount * sizeof(uint32)))
        {
            return EmuStatusAccessViolation;
        }

        SegmentBuffers.reset(new(std::nothrow) PVOID[SegmentCount]);
        Buffer.reset(new(std::nothrow) BYTE[Length]);
        if(SegmentBuffers == nullptr || Buffer == nullptr)
        {
            return EmuStatusInsufficientResources;
        }

        for(SIZE_T Index = 0; Index < SegmentCount; ++Index)
        {
            uint32 GuestAddress = 0;
            memcpy(&GuestAddress, static_cast<BYTE*>(SegmentArray) + Index * sizeof(GuestAddress),
                   sizeof(GuestAddress));
            SegmentBuffers[Index] = reinterpret_cast<PVOID>(static_cast<uintptr_t>(GuestAddress));

            const SIZE_T Offset = Index * SegmentSize;
            const ULONG SegmentLength =
                static_cast<ULONG>(std::min<SIZE_T>(SegmentSize, static_cast<SIZE_T>(Length) - Offset));
            const bool ValidSegment = ReadFromFile
                                          ? EmuIsWritableMemoryRange(SegmentBuffers[Index], SegmentLength)
                                          : EmuIsReadableMemoryRange(SegmentBuffers[Index], SegmentLength);
            if(!ValidSegment)
            {
                return EmuStatusAccessViolation;
            }

            if(!ReadFromFile)
            {
                memcpy(Buffer.get() + Offset, SegmentBuffers[Index], SegmentLength);
            }
        }
    }

    HANDLE CompletionEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    if(CompletionEvent == NULL)
    {
        return EmuStatusInsufficientResources;
    }

    NtDll::IO_STATUS_BLOCK HostIoStatus{};
    NTSTATUS Status = ReadFromFile
                          ? NtDll::NtReadFile(FileHandle, CompletionEvent, NULL, NULL, &HostIoStatus,
                                              Buffer.get(), Length, static_cast<NtDll::PLARGE_INTEGER>(ByteOffset), 0)
                          : NtDll::NtWriteFile(FileHandle, CompletionEvent, NULL, NULL, &HostIoStatus,
                                               Buffer.get(), Length, static_cast<NtDll::PLARGE_INTEGER>(ByteOffset), 0);
    if(Status == STATUS_PENDING)
    {
        Status = NtDll::NtWaitForSingleObject(CompletionEvent, FALSE, NULL);
        if(Status == STATUS_SUCCESS)
        {
            Status = HostIoStatus.Status;
        }
    }
    CloseHandle(CompletionEvent);

    const ::ULONG_PTR Information = reinterpret_cast<::ULONG_PTR>(HostIoStatus.Information);
    if(ReadFromFile && NT_SUCCESS(Status))
    {
        const ::ULONG_PTR Transferred = std::min<::ULONG_PTR>(Information, Length);
        for(SIZE_T Index = 0; Index < SegmentCount; ++Index)
        {
            const ::ULONG_PTR Offset = Index * SegmentSize;
            if(Offset >= Transferred)
            {
                break;
            }

            const SIZE_T SegmentLength = static_cast<SIZE_T>(
                std::min<::ULONG_PTR>(SegmentSize, Transferred - Offset));
            memcpy(SegmentBuffers[Index], Buffer.get() + Offset, SegmentLength);
        }
    }

    EmuFinishFileIo(IoStatusBlock, Status, Information, Event, ApcRoutine, ApcContext);
    return Status;
}

extern "C" NTSTATUS NTAPI EmuNtReadFileScatter(
    IN HANDLE FileHandle,
    IN HANDLE Event OPTIONAL,
    IN PVOID ApcRoutine OPTIONAL,
    IN PVOID ApcContext,
    OUT PVOID IoStatusBlock,
    OUT PVOID SegmentArray,
    IN ULONG Length,
    IN xboxkrnl::PLARGE_INTEGER ByteOffset OPTIONAL)
{
    EmuSwapFS(); // Win2k/XP FS
    const NTSTATUS Status = EmuSegmentedFileIo(true, FileHandle, Event, ApcRoutine, ApcContext,
                                               static_cast<xboxkrnl::PIO_STATUS_BLOCK>(IoStatusBlock), SegmentArray, Length, ByteOffset);
    EmuSwapFS(); // Xbox FS
    return Status;
}

extern "C" NTSTATUS NTAPI EmuNtWriteFileGather(
    IN HANDLE FileHandle,
    IN PVOID Event,
    IN PVOID ApcRoutine,
    IN PVOID ApcContext,
    OUT PVOID IoStatusBlock,
    IN PVOID SegmentArray,
    IN ULONG Length,
    IN PVOID ByteOffset)
{
    EmuSwapFS(); // Win2k/XP FS
    const NTSTATUS Status = EmuSegmentedFileIo(false, FileHandle, Event, ApcRoutine, ApcContext,
                                               static_cast<xboxkrnl::PIO_STATUS_BLOCK>(IoStatusBlock), SegmentArray, Length, ByteOffset);
    EmuSwapFS(); // Xbox FS
    return Status;
}

// Release all cursor and scratch storage references in host FS, before
// signaling the guest or allowing an I/O completion to run.
NTSTATUS EmuReadDirectoryEntry(HANDLE FileHandle, NtDll::UNICODE_STRING& NtFileMask,
                               BOOLEAN restart, xboxkrnl::FILE_DIRECTORY_INFORMATION* FileInformation,
                               ULONG Length, ULONG& written, char (&name)[MAX_PATH * MB_LEN_MAX + 1])
{
    constexpr ULONG headerBytes = offsetof(xboxkrnl::FILE_DIRECTORY_INFORMATION, FileName);
    constexpr ULONG capacity = headerBytes + MAX_PATH * sizeof(wchar_t);
    std::shared_ptr<EmuDirectoryCursor> cursor;
    try
    {
        cursor = EmuDirectoryCursorForHandle(FileHandle);
    }
    catch(const std::bad_alloc&)
    {
        return EmuStatusInsufficientResources;
    }
    const std::lock_guard lock(cursor->mutex);
    if(restart)
    {
        cursor->pending.reset();
    }
    // A native read advances the cursor even if the converted name is too
    // large. Retry that same entry until the guest can accept it.
    auto storage = std::move(cursor->pending);
    const bool cached = storage != nullptr;
    HANDLE completion = nullptr;
    if(!cached)
    {
        storage.reset(new(std::nothrow) BYTE[capacity]{});
        if(!storage)
        {
            return EmuStatusInsufficientResources;
        }
        completion = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if(!completion)
        {
            return EmuStatusInsufficientResources;
        }
    }
    auto* entry = reinterpret_cast<NtDll::FILE_DIRECTORY_INFORMATION*>(storage.get());
    NTSTATUS ret = STATUS_SUCCESS;
    for(;;)
    {
        if(!cached)
        {
            NtDll::IO_STATUS_BLOCK hostStatus{};
            // Request one entry so the host cursor never skips the rest of a batch.
            ret = NtDll::NtQueryDirectoryFile(
                FileHandle, completion, nullptr, nullptr, &hostStatus, entry, capacity,
                NtDll::FileDirectoryInformation, TRUE, &NtFileMask, restart);
            restart = FALSE;
            if(ret == STATUS_PENDING)
            {
                ret = NtDll::NtWaitForSingleObject(completion, FALSE, nullptr);
                if(ret == STATUS_SUCCESS)
                {
                    ret = hostStatus.Status;
                }
            }
            if(ret != STATUS_SUCCESS)
            {
                break;
            }
        }
        if(entry->FileNameLength >= MAX_PATH * sizeof(wchar_t))
        {
            ret = EmuStatusObjectNameInvalid;
            break;
        }
        entry->FileName[entry->FileNameLength / sizeof(wchar_t)] = L'\0';
        const auto bytes = wcstombs(name, entry->FileName, sizeof(name));
        if(bytes >= sizeof(name))
        {
            ret = EmuStatusObjectNameInvalid;
            break;
        }
        if(!cached && (strcmp(name, ".") == 0 || strcmp(name, "..") == 0))
        {
            continue;
        }
        if(bytes > Length - headerBytes)
        {
            cursor->pending = std::move(storage);
            ret = EmuStatusBufferTooSmall;
            break;
        }
        written = headerBytes + static_cast<ULONG>(bytes);
        memcpy(FileInformation, entry, headerBytes);
        FileInformation->FileNameLength = static_cast<ULONG>(bytes);
        memcpy(FileInformation->FileName, name, bytes + (written < Length ? 1 : 0));
        break;
    }
    if(completion)
    {
        CloseHandle(completion);
    }
    return ret;
}
