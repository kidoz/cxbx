#define POINTER_64 __ptr64
#include "file_handles.h"
#include "core/environment.h"
#include "guest_drive_layout.h"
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
    cxbx::kernel::GuestDriveLayout layout;

    // Without a system partition the title directory is borrowed as-is.
    HANDLE System() const { return system ? system.get() : xbe.get(); }
};

GuestDrives drives;

Directory OpenDirectory(const std::filesystem::path& path, DWORD share)
{
    std::error_code error;
    if(!std::filesystem::is_directory(path, error))
    {
        return {};
    }
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    return Directory(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}
} // namespace

const char* EmuInitializeGuestDrives(const char* xbeDirectory, const char* dataRoot, DWORD titleId, DWORD version)
try
{
    if(std::strlen(dataRoot) + sizeof("\\CxbxCacheX\\12345678\\CACHE") > MAX_PATH)
    {
        return "Title storage path is too long.";
    }

    GuestDrives pending;
    // The disc cache renames completed files into the root while D: is mounted.
    pending.xbe = OpenDirectory(xbeDirectory, FILE_SHARE_READ | FILE_SHARE_WRITE);
    if(!pending.xbe)
    {
        return "Could not map D:";
    }
    char root[MAX_PATH]{};
    if(cxbx::platform::ReadEnvironment("CXBX_SYSTEM_PARTITION", root, MAX_PATH) >= MAX_PATH - 32)
    {
        return "Could not map Xbox hard disk partitions";
    }
    auto& layout = pending.layout;
    if(const auto* failure = layout.Prepare(dataRoot, root, titleId, version))
    {
        return failure;
    }
    constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    pending.user = OpenDirectory(layout.user, share);
    if(!layout.system.empty())
    {
        pending.system = OpenDirectory(layout.system, share);
    }
    if(!pending.user || (!layout.system.empty() && !pending.system))
    {
        return "Could not map Xbox hard disk partitions";
    }
    // A rename into a volume root opens the parent for write access.
    // The persistent drive handle must share those directory operations.
    pending.t = OpenDirectory(layout.t, share);
    pending.u = OpenDirectory(layout.u, share);
    pending.z = OpenDirectory(layout.z, share);
    pending.x = OpenDirectory(layout.x, share);
    pending.y = OpenDirectory(layout.y, share);
    if(!pending.t || !pending.u || !pending.z || !pending.x || !pending.y)
    {
        return "Could not open title data or cache directory.";
    }

    // Only publish a complete mapping. Any failed open releases all handles
    // acquired so far without closing the borrowed system root twice.
    drives = std::move(pending);
    return nullptr;
}

catch(const std::exception&)
{
    return "Could not prepare guest storage.";
}

bool EmuResolveSystemDirectory(char* relative, std::size_t capacity)
{
    return drives.layout.ResolveSystemDirectory(relative, capacity);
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
