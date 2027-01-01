// SPDX-License-Identifier: MIT
#define _XBOXKRNL_LOCAL_
#define POINTER_64 __ptr64
#include <windows.h>
namespace NtDll
{
#include "ntdll_emulation.h"
}

#include "win32/native_sync.h"

#include "win32/native_file.h"
#include <cstddef>
#include <cwchar>

namespace cxbx::platform
{
ReadOnlyFileView::~ReadOnlyFileView()
{
    if(view)
        UnmapViewOfFile(view);
}

bool ReadOnlyFileView::Open(void* file, unsigned long offset)
{
    LARGE_INTEGER length{};
    if(view || !file || file == INVALID_HANDLE_VALUE || !GetFileSizeEx(file, &length) ||
       length.QuadPart <= offset || length.QuadPart > MAXDWORD)
        return false;

    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const DWORD delta = offset % info.dwAllocationGranularity;
    const DWORD start = offset - delta;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if(!mapping)
        return false;
    view = MapViewOfFile(mapping, FILE_MAP_READ, 0, start, length.LowPart - start);
    CloseHandle(mapping);
    if(!view)
        return false;
    data = static_cast<const unsigned char*>(view) + delta;
    size = length.LowPart - offset;
    return true;
}

namespace
{
struct FileAttributes
{
    NtDll::UNICODE_STRING name{};
    NtDll::OBJECT_ATTRIBUTES value{};

    explicit FileAttributes(const NativeFilePath& path)
    {
        NtDll::RtlInitUnicodeString(&name, path.name);
        InitializeObjectAttributes(&value, &name, path.flags, path.root, nullptr);
    }
};

// The caller's scratch buffer and status block must outlive pending I/O.
// Wait on a private event so another operation on this file cannot wake us.
template <class Submit>
long SubmitAndWait(NtDll::IO_STATUS_BLOCK& status, Submit submit)
{
    const auto completion = NativeSync::Event(false, false);
    if(!completion.handle)
    {
        return static_cast<long>(0xc000009au);
    }
    auto result = submit(completion.handle);
    if(result == 0x103) // STATUS_PENDING
    {
        result = completion.Wait(false, nullptr);
        if(result == 0)
        {
            result = status.Status;
        }
    }
    completion.Close();
    return result;
}
} // namespace

long NativeFilePath::Open(void** out, ULONG access, void* status, void* allocation, ULONG attributes,
                          ULONG share, ULONG disposition, ULONG options) const
{
    FileAttributes path(*this);
    return NtDll::NtCreateFile(out, access, &path.value, static_cast<NtDll::PIO_STATUS_BLOCK>(status),
                               static_cast<NtDll::PLARGE_INTEGER>(allocation), attributes, share, disposition, options, nullptr, 0);
}

long NativeFilePath::Delete() const
{
    FileAttributes path(*this);
    return NtDll::NtDeleteFile ? NtDll::NtDeleteFile(&path.value) : static_cast<long>(0xc0000002u);
}

long NativeFilePath::Attributes(void* out) const
{
    FileAttributes path(*this);
    return NtDll::NtQueryFullAttributesFile(&path.value, out);
}

bool NativeFilePath::RemoveEmptyDirectory() const
{
    wchar_t path[1024];
    auto length = GetFinalPathNameByHandleW(root, path, 1024, FILE_NAME_NORMALIZED);
    if(!length || length >= 1023 || !*name)
    {
        return false;
    }
    if(path[length - 1] != L'\\')
    {
        path[length++] = L'\\';
    }
    const auto size = std::wcslen(name);
    if(size >= 1024 - length)
    {
        return false;
    }
    std::wmemcpy(path + length, name, size + 1);
    return RemoveDirectoryW(path);
}

long NativeFile::Transfer(bool read, void* event, void* apc, void* context, void* status,
                          void* buffer, ULONG length, void* offset) const
{
    const auto submit = read ? NtDll::NtReadFile : NtDll::NtWriteFile;
    return submit(handle, event, apc, context, status, buffer, length, static_cast<NtDll::PLARGE_INTEGER>(offset), nullptr);
}

long NativeFile::TransferAndWait(bool read, void* buffer, ULONG length, void* offset, ULONG& information) const
{
    NtDll::IO_STATUS_BLOCK status{};
    const auto result = SubmitAndWait(status, [&](HANDLE event)
                                      { return Transfer(read, event, nullptr, nullptr, &status, buffer, length, offset); });
    information = reinterpret_cast<ULONG_PTR>(status.Information);
    return result;
}

long NativeFile::ReadDirectory(void* storage, ULONG capacity, wchar_t* mask, bool restart) const
{
    static_assert(offsetof(NtDll::FILE_DIRECTORY_INFORMATION, FileName) == DirectoryHeader);
    static_assert(offsetof(NtDll::FILE_DIRECTORY_INFORMATION, FileNameLength) == DirectoryHeader - sizeof(ULONG));
    NtDll::UNICODE_STRING filter{};
    NtDll::RtlInitUnicodeString(&filter, mask);
    NtDll::IO_STATUS_BLOCK status{};
    return SubmitAndWait(status, [&](HANDLE event)
                         {
        // Read one entry so the cursor never skips the rest of a batch.
        return NtDll::NtQueryDirectoryFile(handle, event, nullptr, nullptr, &status, storage, capacity,
                                           NtDll::FileDirectoryInformation, TRUE, &filter, restart); });
}

long NativeFile::Query(void* status, void* buffer, ULONG length, ULONG type, bool volume) const
{
    auto* io = static_cast<NtDll::PIO_STATUS_BLOCK>(status);
    auto* info = static_cast<NtDll::PFILE_FS_SIZE_INFORMATION>(buffer);
    if(volume)
    {
        return NtDll::NtQueryVolumeInformationFile(handle, io, info, length, static_cast<NtDll::FS_INFORMATION_CLASS>(type));
    }
    return NtDll::NtQueryInformationFile(handle, io, info, length, static_cast<NtDll::FILE_INFORMATION_CLASS>(type));
}

long NativeFile::SetInfo(void* status, void* buffer, ULONG length, ULONG type) const
{
    return NtDll::NtSetInformationFile(handle, status, buffer, length, type);
}

bool NativeFile::Flush() const
{
    return FlushFileBuffers(handle);
}

ULONG NativeFile::Wait(ULONG milliseconds) const
{
    return WaitForSingleObject(handle, milliseconds);
}
} // namespace cxbx::platform
