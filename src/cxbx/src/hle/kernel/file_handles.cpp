#define POINTER_64 __ptr64
#include "file_handles.h"
#include "kernel_lifecycle.h"

#include <cstdio>
#include <cstring>
#include <memory>

namespace
{
struct CloseDirectory
{
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Directory = std::unique_ptr<void, CloseDirectory>;

struct GuestDrives
{
    Directory xbe, user, system, t, u, z, x, y;
    char dashboardDataName[32]{};
    bool recoveryLayout = false;

    // Without a system partition the title directory is borrowed as-is.
    HANDLE System() const { return system ? system.get() : xbe.get(); }
};

GuestDrives drives;

Directory OpenDirectory(const char* path, DWORD share = FILE_SHARE_READ)
{
    const DWORD attributes = GetFileAttributesA(path);
    if(attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
        return {};
    HANDLE handle = CreateFileA(path, GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    return Directory(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

bool EnsureDirectory(const char* path)
{
    if(CreateDirectoryA(path, nullptr))
        return true;
    if(GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool MapPartitions(GuestDrives& pending, const char* dataRoot, DWORD version)
{
    // Never expose the storage root itself as an Xbox volume.
    constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    char path[MAX_PATH]{};
    sprintf_s(path, "%s\\CxbxPartition1", dataRoot);
    if(!EnsureDirectory(path))
        return false;
    pending.user = OpenDirectory(path, share);
    if(!pending.user)
        return false;

    char root[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", root, MAX_PATH);
    if(!length)
        return true;
    if(length >= MAX_PATH - 32)
        return false;
    pending.system = OpenDirectory(root, share);
    if(!pending.system)
        return false;

    // An unpacked recovery volume names the versioned data directory
    // XDASHDATA. Prefer the installed directory if both layouts exist.
    sprintf_s(path, "%s\\xboxdashdata.%08lx", root, version);
    if(GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES)
    {
        sprintf_s(path, "%s\\XDASHDATA", root);
        const DWORD attributes = GetFileAttributesA(path);
        if(attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            sprintf_s(pending.dashboardDataName, "xboxdashdata.%08lx", version);
            sprintf_s(path, "%s\\XDASH", root);
            const DWORD dash = GetFileAttributesA(path);
            pending.recoveryLayout = dash != INVALID_FILE_ATTRIBUTES && (dash & FILE_ATTRIBUTE_DIRECTORY);
        }
    }
    return true;
}
} // namespace

const char* EmuInitializeGuestDrives(const char* xbeDirectory, const char* dataRoot, DWORD titleId, DWORD version)
{
    if(std::strlen(dataRoot) + sizeof("\\CxbxCacheX\\12345678\\CACHE") > MAX_PATH)
        return "Title storage path is too long.";

    GuestDrives pending;
    pending.xbe = OpenDirectory(xbeDirectory);
    if(!pending.xbe)
        return "Could not map D:";
    if(!MapPartitions(pending, dataRoot, version))
        return "Could not map Xbox hard disk partitions";

    // Keep each cache partition distinct. Only Z: has a CACHE subdirectory.
    struct Mount
    {
        const char* folder;
        Directory& handle;
        const char* failure;
        bool createCache = false;
    };
    const Mount mounts[] = {
        { "TDATA", pending.t, "Could not map T:" },
        { "UDATA", pending.u, "Could not map U:" },
        { "CxbxCache", pending.z, "Could not map Z:", true },
        { "CxbxCacheX", pending.x, "Could not map X:" },
        { "CxbxCacheY", pending.y, "Could not map Y:" },
    };
    for(const auto& mount : mounts)
    {
        char path[MAX_PATH]{};
        sprintf_s(path, "%s\\%s", dataRoot, mount.folder);
        if(!EnsureDirectory(path))
            return mount.failure;
        sprintf_s(path, "%s\\%s\\%08lx", dataRoot, mount.folder, titleId);
        if(!EnsureDirectory(path))
            return mount.failure;
        mount.handle = OpenDirectory(path);
        if(!mount.handle)
            return mount.failure;
        if(mount.createCache)
        {
            strcat_s(path, "\\CACHE");
            if(!EnsureDirectory(path))
                return mount.failure;
        }
    }

    // Only publish a complete mapping. Any failed open releases all handles
    // acquired so far without closing the borrowed system root twice.
    drives = std::move(pending);
    return nullptr;
}

bool EmuResolveSystemDirectory(char* relative, std::size_t capacity)
{
    const auto length = std::strlen(drives.dashboardDataName);
    if(length && _strnicmp(relative, drives.dashboardDataName, length) == 0 &&
       (relative[length] == '\\' || relative[length] == '\0'))
    {
        constexpr char directory[] = "XDASHDATA";
        std::memmove(relative + sizeof(directory) - 1, relative + length, std::strlen(relative + length) + 1);
        std::memcpy(relative, directory, sizeof(directory) - 1);
    }
    else if(drives.recoveryLayout && *relative &&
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
        drives.System(), drives.xbe.get(), drives.t.get(), drives.u.get(), drives.z.get(), drives.x.get(), drives.y.get(),
        drives.user.get()
    };
    for(SIZE_T i = 0; i < sizeof(KnownRoots) / sizeof(KnownRoots[0]); ++i)
    {
        if(KnownRoots[i] != NULL && KnownRoots[i] != INVALID_HANDLE_VALUE &&
           RootDirectory == KnownRoots[i])
        {
            readOnly = drives.System() != drives.xbe.get() && RootDirectory == drives.System();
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
            readOnly = drives.System() != drives.xbe.get() && Root == drives.System();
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
            return drives.xbe.get();
        case cxbx::kernel::GuestFileRoot::UserPartition:
            return drives.user.get();
        case cxbx::kernel::GuestFileRoot::SystemPartition:
            return drives.System();
        case cxbx::kernel::GuestFileRoot::TData:
            return drives.t.get();
        case cxbx::kernel::GuestFileRoot::UData:
            return drives.u.get();
        case cxbx::kernel::GuestFileRoot::ZCache:
            return drives.z.get();
        case cxbx::kernel::GuestFileRoot::XCache:
            return drives.x.get();
        case cxbx::kernel::GuestFileRoot::YCache:
            return drives.y.get();
        default:
            return NULL;
    }
}
