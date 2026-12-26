#define POINTER_64 __ptr64
#include "framebuffer_dump.h"
#include "detached_thread.h"
#include "../runtime/runtime_options.h"

#include <cstdio>
#include <memory>
#include <mutex>
#include <new>

namespace cxbx::kernel
{
namespace
{
// Allocation tracking takes this lock after resolving aliases. The worker
// only needs it while copying the selected surface into host storage.
std::mutex surfaceMutex;
const void* surface = nullptr;
bool running = false;
unsigned nextDump = 0;

bool WriteBitmap(const char* path, const unsigned char* pixels)
{
    FILE* file = nullptr;
    if(fopen_s(&file, path, "wb") != 0)
        return false;

    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    header.bfType = 0x4D42;
    header.bfOffBits = sizeof(header) + sizeof(info);
    header.bfSize = header.bfOffBits + FramebufferBytes;
    info.biSize = sizeof(info);
    info.biWidth = FramebufferWidth;
    info.biHeight = -FramebufferHeight;
    info.biPlanes = 1;
    info.biBitCount = 32;
    const bool written = std::fwrite(&header, sizeof(header), 1, file) == 1 &&
                         std::fwrite(&info, sizeof(info), 1, file) == 1 &&
                         std::fwrite(pixels, FramebufferBytes, 1, file) == 1;
    return std::fclose(file) == 0 && written;
}

DWORD WINAPI Dump(void*)
{
    char directory[MAX_PATH]{};
    const DWORD length = GetTempPathA(sizeof(directory), directory);
    std::unique_ptr<unsigned char[]> pixels(new(std::nothrow) unsigned char[FramebufferBytes]);
    const unsigned budget = runtime::ScanoutDumpBudget();
    while(length && length < sizeof(directory) && pixels)
    {
        Sleep(3000);
        unsigned index;
        ULONG_PTR address;
        bool copied;
        {
            const std::lock_guard lock(surfaceMutex);
            if(!surface)
            {
                running = false;
                return 0;
            }
            address = reinterpret_cast<ULONG_PTR>(surface);
            index = nextDump++;
            // Guest page protection can change independently of allocation lifetime.
            copied = ReadProcessMemory(GetCurrentProcess(), surface, pixels.get(), FramebufferBytes, nullptr) != FALSE;
        }
        if(copied)
        {
            char path[MAX_PATH + 32];
            std::snprintf(path, sizeof(path), "%scxbx_frame%u.bmp", directory, index);
            if(WriteBitmap(path, pixels.get()))
                std::printf("EmuKrnl: dumped framebuffer 0x%.08lX -> %s\n", static_cast<ULONG>(address), path);
        }
        if(index + 1 == budget)
            break;
    }
    const std::lock_guard lock(surfaceMutex);
    running = false;
    surface = nullptr;
    return 0;
}
} // namespace

void TrackFramebuffer(const void* address, unsigned bytes)
{
    if(bytes != FramebufferBytes)
        return;
    const std::lock_guard lock(surfaceMutex);
    if(surface || nextDump >= runtime::ScanoutDumpBudget())
        return;
    if(!running && !platform::StartDetachedThread(Dump))
    {
        std::printf("EmuKrnl: could not start framebuffer dump (error %lu)\n", GetLastError());
        return;
    }
    running = true;
    surface = address;
}

void RetireFramebuffer(const void* address)
{
    const std::lock_guard lock(surfaceMutex);
    if(surface == address)
        surface = nullptr;
}
} // namespace cxbx::kernel
