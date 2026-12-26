#pragma once

// Included after the Xbox kernel declarations.
void EmuCompleteIoStatus(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information);
void EmuFinishFileIo(xboxkrnl::PIO_STATUS_BLOCK IoStatusBlock, NTSTATUS Status, ::ULONG_PTR Information,
                     HANDLE Event, PVOID ApcRoutine, PVOID ApcContext);

inline constexpr NTSTATUS EmuStatusObjectNameInvalid = (NTSTATUS)0xC0000033;
inline constexpr NTSTATUS EmuStatusBufferTooSmall = (NTSTATUS)0xC0000023;

NTSTATUS EmuReadDirectoryEntry(HANDLE FileHandle, NtDll::UNICODE_STRING& NtFileMask,
                               BOOLEAN restart, xboxkrnl::FILE_DIRECTORY_INFORMATION* FileInformation,
                               ULONG Length, ULONG& written, char (&name)[MAX_PATH * MB_LEN_MAX + 1]);
