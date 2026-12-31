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
    Directory xbe, user, system, t, u, z, x, y, n;
    std::filesystem::path secondary, selection;
    bool mounted = false;
    bool secondaryMounted = false;
    bool swapped = false;
    cxbx::kernel::GuestDriveLayout layout;

    // Without a system partition the title directory is borrowed as-is.
    HANDLE System() const { return system ? system.get() : xbe.get(); }
};

GuestDrives drives;
std::mutex utilityMutex;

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

// Pin each ancestor while walking the title cache. Open the link itself
// and never descend through a junction or a directory symlink.
Directory PinCacheEntry(const std::filesystem::path& path, DWORD access, BY_HANDLE_FILE_INFORMATION& info)
{
    HANDLE handle = CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if(handle == INVALID_HANDLE_VALUE)
    {
        return {};
    }
    Directory entry(handle);
    if(!GetFileInformationByHandle(handle, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        return {};
    }
    return entry;
}

bool ClearCacheContents(const std::filesystem::path& directory)
{
    for(const auto& child : std::filesystem::directory_iterator(directory))
    {
        BY_HANDLE_FILE_INFORMATION info{};
        const auto entry = PinCacheEntry(child.path(), DELETE | FILE_READ_ATTRIBUTES, info);
        if(!entry || ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !ClearCacheContents(child.path())))
        {
            return false;
        }
        FILE_DISPOSITION_INFO disposition{ TRUE };
        if(!SetFileInformationByHandle(entry.get(), FileDispositionInfo, &disposition, sizeof(disposition)))
        {
            return false;
        }
    }
    return true;
}
bool FormatCache(const std::filesystem::path& path, HANDLE handle)
{
    const auto folder = path.parent_path().filename();
    if(!handle || (folder != "CxbxCache" && folder != "CxbxCacheN"))
    {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info{}, mounted{};
    const auto parent = PinCacheEntry(path.parent_path(), FILE_READ_ATTRIBUTES, info);
    if(!parent)
    {
        return false;
    }
    const auto root = PinCacheEntry(path, FILE_READ_ATTRIBUTES, info);
    if(!root || !GetFileInformationByHandle(handle, &mounted) ||
       mounted.dwVolumeSerialNumber != info.dwVolumeSerialNumber ||
       mounted.nFileIndexHigh != info.nFileIndexHigh || mounted.nFileIndexLow != info.nFileIndexLow)
    {
        return false;
    }
    return ClearCacheContents(path) && std::filesystem::create_directory(path / "CACHE");
}

bool FormatUtility(const GuestDrives& mapping, bool secondary)
{
    return secondary != mapping.swapped ? FormatCache(mapping.secondary, mapping.n.get())
                                        : FormatCache(mapping.layout.z, mapping.z.get());
}
} // namespace

bool EmuMountUtilityDrive(bool format)
try
{
    const std::lock_guard lock(utilityMutex);
    if(!drives.z || (format && !FormatUtility(drives, false)))
    {
        return false;
    }
    drives.mounted = true;
    return true;
}
catch(const std::exception&)
{
    return false;
}

bool EmuMountSecondaryUtilityDrive()
try
{
    const std::lock_guard lock(utilityMutex);
    if(!drives.mounted || drives.secondaryMounted || !FormatUtility(drives, true))
    {
        return false;
    }
    drives.secondaryMounted = true;
    return true;
}
catch(const std::exception&)
{
    return false;
}

bool EmuSwapUtilityDrives()
try
{
    const std::lock_guard lock(utilityMutex);
    if(!drives.mounted || !drives.secondaryMounted)
    {
        return false;
    }
    // A per-title empty directory tracks the retained partition. Do not
    // rename live cache roots or invalidate handles opened before the swap.
    const auto* marker = drives.selection.c_str();
    if(!(drives.swapped ? RemoveDirectoryW(marker) : CreateDirectoryW(marker, nullptr)))
    {
        return false;
    }
    drives.swapped = !drives.swapped;
    return true;
}
catch(const std::exception&)
{
    return false;
}

const char* EmuInitializeGuestDrives(const char* xbeDirectory, const char* dataRoot, DWORD titleId, DWORD version,
                                     bool mountUtility, bool formatUtility)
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

    pending.secondary = layout.z.parent_path().parent_path() / "CxbxCacheN" / layout.z.filename();
    pending.selection = pending.secondary;
    pending.selection += ".primary";
    std::filesystem::create_directories(pending.secondary);
    pending.n = OpenDirectory(pending.secondary, share);
    pending.swapped = std::filesystem::is_directory(pending.selection);
    pending.mounted = mountUtility;
    if(!pending.n || (mountUtility && formatUtility && !FormatUtility(pending, false)))
    {
        return "Could not prepare the title utility partition.";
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
        drives.System(), drives.xbe.get(), drives.t.get(), drives.u.get(), drives.z.get(), drives.x.get(), drives.y.get(), drives.n.get(),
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
        case cxbx::kernel::GuestFileRoot::Partition5:
            return drives.z.get();
        case cxbx::kernel::GuestFileRoot::ZCache:
        case cxbx::kernel::GuestFileRoot::NCache:
        {
            const std::lock_guard lock(utilityMutex);
            const bool secondary = Root == cxbx::kernel::GuestFileRoot::NCache;
            if(secondary ? !drives.secondaryMounted : !drives.mounted)
            {
                return nullptr;
            }
            return secondary != drives.swapped ? drives.n.get() : drives.z.get();
        }
        case cxbx::kernel::GuestFileRoot::XCache:
            return drives.x.get();
        case cxbx::kernel::GuestFileRoot::YCache:
            return drives.y.get();
        default:
            return NULL;
    }
}
