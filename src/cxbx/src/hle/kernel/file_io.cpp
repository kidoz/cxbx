#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}
#include <algorithm>
#include <memory>
#include <cstring>

namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "emulation_runtime.h"
#include "fs_emulation.h"
#include "io_completion.h"
#include "file_io.h"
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
        SetEvent(GuestEvent);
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
