#include "win32/log_streams.h"

#define POINTER_64 __ptr64
#include <windows.h>
#include <cstdio>
#include <fcntl.h>
#include <io.h>

namespace cxbx::platform
{
namespace
{
void RedirectStream(DWORD handle, FILE* stream, const char* path, bool unbuffered)
{
    // GUI processes can start without CRT descriptors for stdout or stderr.
    // Establish a stream before duplicating a handle onto its descriptor.
    if(_fileno(stream) < 0)
    {
        FILE* redirected = nullptr;
        if(freopen_s(&redirected, "NUL", "w", stream) != 0)
        {
            return;
        }
    }

    // FILE_APPEND_DATA keeps writes at EOF even when another process writes
    // between flushes. freopen_s on the log itself denies other writers.
    HANDLE file = CreateFileA(path ? path : "NUL", path ? FILE_APPEND_DATA : GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              path ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if(file == INVALID_HANDLE_VALUE)
    {
        return;
    }
    const int source = _open_osfhandle(reinterpret_cast<intptr_t>(file), _O_TEXT | _O_WRONLY);
    if(source < 0)
    {
        CloseHandle(file);
        return;
    }

    fflush(stream);
    const int destination = _fileno(stream);
    if(_dup2(source, destination) == 0)
    {
        SetStdHandle(handle, reinterpret_cast<HANDLE>(_get_osfhandle(destination)));
        clearerr(stream);
        setvbuf(stream, nullptr, unbuffered ? _IONBF : _IOFBF, unbuffered ? 0 : 64 * 1024);
    }
    if(source != destination)
    {
        _close(source);
    }
}
} // namespace

void RedirectLogStreams(const char* path, bool unbuffered)
{
    RedirectStream(STD_OUTPUT_HANDLE, stdout, path, unbuffered);
    RedirectStream(STD_ERROR_HANDLE, stderr, path, unbuffered);
}
} // namespace cxbx::platform
