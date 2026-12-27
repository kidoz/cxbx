#include "runtime_log.h"
#include "core/environment.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>

bool EmuGetLogFile(char* szLogFile, DWORD dwLogFileSize)
{
    DWORD dwLogFile = cxbx::platform::ReadEnvironment("CXBX_LOG_FILE", szLogFile, dwLogFileSize);

    return dwLogFile != 0 && dwLogFile < dwLogFileSize;
}

static void EmuRedirectStdStream(DWORD StdHandle, int FileDescriptor, FILE* Stream, const char* Path, DWORD CreationDisposition)
{
    // stdout and stderr have independent handles. Append each write at
    // the current end even when the other stream has just flushed.
    const DWORD access = CreationDisposition == OPEN_ALWAYS ? FILE_APPEND_DATA : GENERIC_WRITE;
    HANDLE hFile = CreateFileA(Path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CreationDisposition, FILE_ATTRIBUTE_NORMAL, NULL);

    if(hFile == INVALID_HANDLE_VALUE)
    {
        return;
    }

    int NewDescriptor = _open_osfhandle((intptr_t)hFile, _O_TEXT);

    if(NewDescriptor < 0)
    {
        CloseHandle(hFile);
        return;
    }

    if(_dup2(NewDescriptor, FileDescriptor) == 0)
    {
        SetStdHandle(StdHandle, (HANDLE)_get_osfhandle(FileDescriptor));
        if(cxbx::platform::HasEnvironment("CXBX_LOG_UNBUFFERED"))
        {
            setvbuf(Stream, NULL, _IONBF, 0);
        }
        else
        {
            setvbuf(Stream, NULL, _IOFBF, 64 * 1024);
        }
    }

    if(NewDescriptor != FileDescriptor)
    {
        _close(NewDescriptor);
    }
}

void EmuConfigureLogFile()
{
    char szLogFile[260];

    if(EmuGetLogFile(szLogFile, sizeof(szLogFile)))
    {
        EmuRedirectStdStream(STD_OUTPUT_HANDLE, 1, stdout, szLogFile, OPEN_ALWAYS);
        EmuRedirectStdStream(STD_ERROR_HANDLE, 2, stderr, szLogFile, OPEN_ALWAYS);
        return;
    }

    EmuRedirectStdStream(STD_OUTPUT_HANDLE, 1, stdout, "NUL", OPEN_EXISTING);
    EmuRedirectStdStream(STD_ERROR_HANDLE, 2, stderr, "NUL", OPEN_EXISTING);
}
