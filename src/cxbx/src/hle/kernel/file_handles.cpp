#include "emulation_runtime.h"
#include "file_handles.h"

#include <mutex>
#include <set>

static std::mutex g_EmuUnbufferedFileHandlesMutex;
static std::set<HANDLE> g_EmuUnbufferedFileHandles;

bool EmuIsUnbufferedFileHandle(HANDLE Handle)
{
    const std::lock_guard<std::mutex> Lock(g_EmuUnbufferedFileHandlesMutex);
    return g_EmuUnbufferedFileHandles.find(Handle) !=
           g_EmuUnbufferedFileHandles.end();
}

void EmuSetUnbufferedFileHandle(HANDLE Handle, bool IsUnbuffered)
{
    const std::lock_guard<std::mutex> Lock(g_EmuUnbufferedFileHandlesMutex);
    if(IsUnbuffered)
    {
        g_EmuUnbufferedFileHandles.insert(Handle);
    }
    else
    {
        g_EmuUnbufferedFileHandles.erase(Handle);
    }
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
bool EmuRootDirectoryIsAllowed(HANDLE RootDirectory)
{
    if(RootDirectory == NULL || RootDirectory == INVALID_HANDLE_VALUE)
    {
        return false;
    }

    const HANDLE KnownRoots[] = {
        g_hCurDir, g_hTDrive, g_hUDrive, g_hZDrive, g_hXDrive, g_hYDrive
    };
    for(SIZE_T i = 0; i < sizeof(KnownRoots) / sizeof(KnownRoots[0]); ++i)
    {
        if(KnownRoots[i] != NULL && KnownRoots[i] != INVALID_HANDLE_VALUE &&
           RootDirectory == KnownRoots[i])
        {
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
