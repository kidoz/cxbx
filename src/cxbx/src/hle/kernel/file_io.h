#pragma once

// Included after the Xbox kernel declarations.
void EmuCompleteIoStatus(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information);
void EmuFinishFileIo(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information,
                     HANDLE Event, PVOID ApcRoutine, PVOID ApcContext);
