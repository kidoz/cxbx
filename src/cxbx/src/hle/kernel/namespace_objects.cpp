// SPDX-License-Identifier: GPL-2.0-or-later
#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}

#include "fs_emulation.h"
#include "core/trace.h"
#include "win32/native_status.h"
#include <cstdio>

#include "file_handles.h"
#include "object_manager.h"
#include "guest_memory_range.h"
#include "win32/native_sync.h"

struct EmuObjectType;
extern "C" EmuObjectType g_EmuObDirectoryObjectType;

extern "C" NTSTATUS NTAPI EmuNtCreateDirectoryObject(
    OUT PHANDLE DirectoryHandle,
    IN xboxkrnl::POBJECT_ATTRIBUTES ObjectAttributes)
{
    PVOID Object = NULL;
    NTSTATUS Status = EmuObCreateObject(&g_EmuObDirectoryObjectType, ObjectAttributes, sizeof(ULONG), &Object);
    if(Status != STATUS_SUCCESS)
    {
        return Status;
    }

    return EmuObInsertObject(Object, ObjectAttributes, 0, DirectoryHandle);
}

extern "C" NTSTATUS NTAPI EmuNtQueryDirectoryObject(
    IN HANDLE DirectoryHandle,
    OUT PVOID Buffer,
    IN ULONG Length,
    IN BOOLEAN ReturnSingleEntry,
    IN BOOLEAN RestartScan,
    IN OUT PULONG Context,
    OUT PULONG ReturnLength)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ReturnLength != NULL)
    {
        *ReturnLength = 0;
    }
    if(Context != NULL)
    {
        *Context = 0;
    }
    if(Buffer != NULL && Length != 0)
    {
        ZeroMemory(Buffer, Length);
    }

    printf("EmuKrnl (0x%X): NtQueryDirectoryObject handle=%p length=0x%.08lX single=%lu restart=%lu.\n",
           cxbx::trace::HostThreadId(), DirectoryHandle, Length, (ULONG)ReturnSingleEntry, (ULONG)RestartScan);

    EmuSwapFS(); // Xbox FS

    return STATUS_SUCCESS;
}

extern "C" NTSTATUS NTAPI EmuNtOpenDirectoryObject(
    OUT PHANDLE DirectoryHandle,
    IN xboxkrnl::POBJECT_ATTRIBUTES ObjectAttributes)
{
    if(DirectoryHandle != 0)
    {
        *DirectoryHandle = 0;
    }

    return STATUS_OBJECT_NAME_NOT_FOUND;
}

extern "C" NTSTATUS NTAPI EmuNtOpenSymbolicLinkObject(
    OUT PHANDLE LinkHandle,
    IN xboxkrnl::POBJECT_ATTRIBUTES ObjectAttributes)
{
    EmuSwapFS(); // Win2k/XP FS

    if(LinkHandle == NULL || ObjectAttributes == NULL || ObjectAttributes->ObjectName == NULL)
    {
        EmuSwapFS(); // Xbox FS
        return static_cast<NTSTATUS>(0xc000000du);
    }

    *LinkHandle = cxbx::platform::NativeSync::Event(true, false).handle;
    EmuRecordGuestHandle(*LinkHandle);
    if(*LinkHandle == NULL)
    {
        EmuSwapFS(); // Xbox FS
        return EmuStatusInsufficientResources;
    }

    EmuSwapFS(); // Xbox FS

    return STATUS_SUCCESS;
}

extern "C" NTSTATUS NTAPI EmuNtQuerySymbolicLinkObject(
    IN HANDLE LinkHandle,
    IN OUT xboxkrnl::PSTRING LinkTarget,
    OUT PULONG ReturnedLength)
{
    EmuSwapFS(); // Win2k/XP FS

    if(ReturnedLength != NULL)
    {
        *ReturnedLength = 0;
    }
    if(LinkTarget != NULL && LinkTarget->Buffer != NULL && LinkTarget->MaximumLength != 0)
    {
        LinkTarget->Buffer[0] = '\0';
    }

    printf("EmuKrnl (0x%X): NtQuerySymbolicLinkObject handle=%p target=%p.\n",
           cxbx::trace::HostThreadId(), LinkHandle, LinkTarget);

    EmuSwapFS(); // Xbox FS

    return STATUS_SUCCESS;
}
