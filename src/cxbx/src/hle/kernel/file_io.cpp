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

#include "win32/native_file.h"
#include "guest_completion.h"
using cxbx::platform::NativeFile;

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
    cxbx::kernel::FinishFileIo(Status, reinterpret_cast<uintptr_t>(Event), ApcRoutine != nullptr, [&]
                               { EmuCompleteIoStatus(IoStatusBlock, Status, Information); }, [](std::uint32_t id)
                               {
            // The guest may already have closed the event. The request
            // completed and the issuing thread still receives its APC.
            EmuSignalGuestEvent(reinterpret_cast<HANDLE>(id));
            return 0u; }, [&]
                               { EmuQueueIoCompletion(ApcRoutine, ApcContext, IoStatusBlock); });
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
    const cxbx::kernel::FileSegments segments{ Length, true };
    if(IoStatusBlock == NULL || !EmuIsWritableMemoryRange(IoStatusBlock, sizeof(*IoStatusBlock)))
    {
        return EmuStatusAccessViolation;
    }

    const auto SegmentCount = segments.Count();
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

            const auto [Offset, SegmentLength] = segments[Index];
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

    ULONG Information{};
    const auto Status = NativeFile{ FileHandle }.TransferAndWait(ReadFromFile, Buffer.get(), Length, ByteOffset, Information);
    if(ReadFromFile && Status >= 0)
    {
        const cxbx::kernel::FileSegments transferred{ (std::min)(Information, Length), true };
        for(ULONG index = 0; index < transferred.Count(); ++index)
        {
            const auto [offset, size] = transferred[index];
            memcpy(SegmentBuffers[index], Buffer.get() + offset, size);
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
NTSTATUS EmuReadDirectoryEntry(HANDLE FileHandle, wchar_t* mask,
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
    if(!cached)
    {
        storage.reset(new(std::nothrow) BYTE[capacity]{});
        if(!storage)
        {
            return EmuStatusInsufficientResources;
        }
    }
    static_assert(headerBytes == NativeFile::DirectoryHeader);
    static_assert(offsetof(xboxkrnl::FILE_DIRECTORY_INFORMATION, FileNameLength) == headerBytes - sizeof(ULONG));
    auto* entry = storage.get();
    NTSTATUS ret = STATUS_SUCCESS;
    for(;;)
    {
        if(!cached)
        {
            ret = NativeFile{ FileHandle }.ReadDirectory(entry, capacity, mask, restart);
            restart = FALSE;
            if(ret != STATUS_SUCCESS)
            {
                break;
            }
        }
        ULONG nameLength{};
        memcpy(&nameLength, entry + headerBytes - sizeof(nameLength), sizeof(nameLength));
        if(nameLength >= MAX_PATH * sizeof(wchar_t) || nameLength % sizeof(wchar_t))
        {
            ret = EmuStatusObjectNameInvalid;
            break;
        }
        auto* filename = reinterpret_cast<wchar_t*>(entry + headerBytes);
        filename[nameLength / sizeof(wchar_t)] = L'\0';
        std::size_t converted = 0;
        if(wcstombs_s(&converted, name, sizeof(name), filename, sizeof(name) - 1) != 0 || !converted)
        {
            ret = EmuStatusObjectNameInvalid;
            break;
        }
        if(!cached && (strcmp(name, ".") == 0 || strcmp(name, "..") == 0))
        {
            continue;
        }
        const auto bytes = converted - 1; // Exclude the terminator from FileNameLength.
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
    return ret;
}
