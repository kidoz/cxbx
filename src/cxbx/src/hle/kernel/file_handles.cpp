#include "emulation_runtime.h"
#include "file_handles.h"

#include "guest_memory_range.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

namespace NtDll
{
#include "ntdll_emulation.h"
}

namespace
{
HANDLE userPartition = nullptr;
HANDLE systemPartition = nullptr;
char dashboardDataName[32]{};
bool recoveryLayout = false;

HANDLE OpenDirectory(const char* path)
{
    const DWORD attributes = GetFileAttributesA(path);
    if(attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        return INVALID_HANDLE_VALUE;
    }
    return CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}
} // namespace

bool EmuInitializePartitions(const char* dataRoot, DWORD titleVersion)
{
    // The title storage root may itself be the host temp directory. Never
    // expose that directory as an Xbox volume.
    char path[MAX_PATH]{};
    if(std::strlen(dataRoot) + sizeof("\\CxbxPartition1") > MAX_PATH ||
       sprintf_s(path, "%s\\CxbxPartition1", dataRoot) < 0 ||
       (!CreateDirectoryA(path, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS))
    {
        return false;
    }
    userPartition = OpenDirectory(path);
    if(userPartition == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    char root[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", root, MAX_PATH);
    if(length == 0)
    {
        systemPartition = g_hCurDir;
        return true;
    }
    if(length >= MAX_PATH - 32)
    {
        return false;
    }
    systemPartition = OpenDirectory(root);
    if(systemPartition == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    // An unpacked recovery volume names the versioned data directory
    // XDASHDATA. Prefer the installed directory if both layouts exist.
    sprintf_s(path, "%s\\xboxdashdata.%08lx", root, titleVersion);
    if(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
    {
        sprintf_s(path, "%s\\XDASHDATA", root);
        const DWORD attributes = GetFileAttributesA(path);
        if(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            sprintf_s(dashboardDataName, "xboxdashdata.%08lx", titleVersion);
            sprintf_s(path, "%s\\XDASH", root);
            const DWORD dash = GetFileAttributesA(path);
            recoveryLayout = dash != INVALID_FILE_ATTRIBUTES && (dash & FILE_ATTRIBUTE_DIRECTORY);
        }
    }
    return true;
}

bool EmuResolveSystemDirectory(char* relative, std::size_t capacity)
{
    const auto length = std::strlen(dashboardDataName);
    if(length && _strnicmp(relative, dashboardDataName, length) == 0 &&
       (relative[length] == '\\' || relative[length] == '\0'))
    {
        constexpr char directory[] = "XDASHDATA";
        std::memmove(relative + sizeof(directory) - 1, relative + length, std::strlen(relative + length) + 1);
        std::memcpy(relative, directory, sizeof(directory) - 1);
    }
    else if(recoveryLayout && *relative &&
            !(_strnicmp(relative, "XODASH", 6) == 0 && (!relative[6] || relative[6] == '\\')))
    {
        // Recovery media splits partition 2 across three sibling folders.
        constexpr char prefix[] = "XDASH\\";
        const auto size = std::strlen(relative) + 1;
        if(size + sizeof(prefix) - 1 > capacity)
        {
            return false;
        }
        std::memmove(relative + sizeof(prefix) - 1, relative, size);
        std::memcpy(relative, prefix, sizeof(prefix) - 1);
    }
    return true;
}

namespace
{
struct FileState
{
    bool unbuffered = false;
    std::shared_ptr<EmuDirectoryCursor> cursor;
};

// Publish duplicates and retire closed handle numbers under the same lock.
// Directory I/O happens after releasing this lock.
std::mutex fileHandlesMutex;
std::map<HANDLE, FileState> fileHandles;
} // namespace

bool EmuIsUnbufferedFileHandle(HANDLE handle)
{
    const std::lock_guard lock(fileHandlesMutex);
    const auto found = fileHandles.find(handle);
    return found != fileHandles.end() && found->second.unbuffered;
}

void EmuRecordFileOpen(HANDLE handle, bool unbuffered)
{
    const std::lock_guard lock(fileHandlesMutex);
    if(unbuffered)
    {
        fileHandles[handle] = FileState{ true, nullptr };
    }
    else
    {
        fileHandles.erase(handle);
    }
}

std::shared_ptr<EmuDirectoryCursor> EmuDirectoryCursorForHandle(HANDLE handle)
{
    const std::lock_guard lock(fileHandlesMutex);
    auto& cursor = fileHandles[handle].cursor;
    if(!cursor)
    {
        cursor = std::make_shared<EmuDirectoryCursor>();
    }
    return cursor;
}

NTSTATUS EmuCloseHostHandle(HANDLE handle)
{
    const std::lock_guard lock(fileHandlesMutex);
    const NTSTATUS status = NtDll::NtClose(handle);
    if(status == 0)
    {
        fileHandles.erase(handle);
    }
    return status;
}

NTSTATUS EmuDuplicateHostHandle(HANDLE source, HANDLE* target, DWORD options)
{
    const std::lock_guard lock(fileHandlesMutex);
    // The guest supplies no desired access mask. Preserve the source rights.
    const NTSTATUS status = NtDll::NtDuplicateObject(GetCurrentProcess(), source, GetCurrentProcess(),
                                                     target, 0, 0, options | DUPLICATE_SAME_ACCESS);
    if(options & DUPLICATE_CLOSE_SOURCE)
    {
        // The source is closed even when duplication fails. Transfer its
        // existing state without allocating a new cursor or map node.
        auto node = fileHandles.extract(source);
        if(status == 0 && target && !node.empty())
        {
            node.key() = *target;
            fileHandles.insert(std::move(node));
        }
        return status;
    }
    if(status != 0 || !target || GetFileType(*target) != FILE_TYPE_DISK)
    {
        return status;
    }

    // Duplication can precede the very first enumeration. Associate both
    // handles before either can advance the shared host cursor.
    try
    {
        auto& state = fileHandles[source];
        if(!state.cursor)
        {
            state.cursor = std::make_shared<EmuDirectoryCursor>();
        }
        fileHandles[*target] = state;
    }
    catch(const std::bad_alloc&)
    {
        NtDll::NtClose(*target);
        *target = nullptr;
        return EmuStatusInsufficientResources;
    }
    return status;
}

static bool EmuPathIsWithinRoot(const char* Path, DWORD PathLength, const char* Root, DWORD RootLength)
{
    while(RootLength > 1 && Root[RootLength - 1] == '\\')
    {
        --RootLength;
    }

    if(PathLength < RootLength || _strnicmp(Path, Root, RootLength) != 0)
    {
        return false;
    }

    return PathLength == RootLength || Path[RootLength] == '\\';
}

// A guest-supplied RootDirectory handle is usable only when it is one of the
// emulator's known drive handles or a directory inside one of those roots.
bool EmuRootDirectoryIsAllowed(HANDLE RootDirectory, bool& readOnly)
{
    readOnly = false;
    if(RootDirectory == NULL || RootDirectory == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    const HANDLE KnownRoots[] = {
        systemPartition, g_hCurDir, g_hTDrive, g_hUDrive, g_hZDrive, g_hXDrive, g_hYDrive,
        userPartition
    };
    for(SIZE_T i = 0; i < sizeof(KnownRoots) / sizeof(KnownRoots[0]); ++i)
    {
        if(KnownRoots[i] != NULL && KnownRoots[i] != INVALID_HANDLE_VALUE &&
           RootDirectory == KnownRoots[i])
        {
            readOnly = systemPartition != g_hCurDir && RootDirectory == systemPartition;
            return true;
        }
    }

    char Candidate[2048];
    const DWORD CandidateLength = GetFinalPathNameByHandleA(
        RootDirectory, Candidate, sizeof(Candidate), FILE_NAME_NORMALIZED);
    if(CandidateLength == 0 || CandidateLength >= sizeof(Candidate))
    {
        return false;
    }

    for(SIZE_T i = 0; i < sizeof(KnownRoots) / sizeof(KnownRoots[0]); ++i)
    {
        const HANDLE Root = KnownRoots[i];
        if(Root == NULL || Root == INVALID_HANDLE_VALUE)
        {
            continue;
        }

        char RootPath[2048];
        const DWORD RootLength = GetFinalPathNameByHandleA(
            Root, RootPath, sizeof(RootPath), FILE_NAME_NORMALIZED);
        if(RootLength == 0 || RootLength >= sizeof(RootPath))
        {
            continue;
        }

        if(EmuPathIsWithinRoot(Candidate, CandidateLength, RootPath, RootLength))
        {
            readOnly = systemPartition != g_hCurDir && Root == systemPartition;
            return true;
        }
    }

    return false;
}

HANDLE EmuHandleForGuestRoot(cxbx::kernel::GuestFileRoot Root)
{
    switch(Root)
    {
        case cxbx::kernel::GuestFileRoot::XbeDirectory:
            return g_hCurDir;
        case cxbx::kernel::GuestFileRoot::UserPartition:
            return userPartition;
        case cxbx::kernel::GuestFileRoot::SystemPartition:
            return systemPartition;
        case cxbx::kernel::GuestFileRoot::TData:
            return g_hTDrive;
        case cxbx::kernel::GuestFileRoot::UData:
            return g_hUDrive;
        case cxbx::kernel::GuestFileRoot::ZCache:
            return g_hZDrive;
        case cxbx::kernel::GuestFileRoot::XCache:
            return g_hXDrive;
        case cxbx::kernel::GuestFileRoot::YCache:
            return g_hYDrive;
        default:
            return NULL;
    }
}
