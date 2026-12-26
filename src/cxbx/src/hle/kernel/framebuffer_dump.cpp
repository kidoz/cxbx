#define POINTER_64 __ptr64
#include "framebuffer_dump.h"
#include "core/detached_thread.h"
#include "../runtime/runtime_options.h"

#include "core/framebuffer_bitmap.h"
#include <windows.h>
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

void Dump(void*)
{
    std::error_code error;
    const auto directory = std::filesystem::temp_directory_path(error);
    std::unique_ptr<unsigned char[]> pixels(new(std::nothrow) unsigned char[FramebufferBytes]);
    const unsigned budget = runtime::ScanoutDumpBudget();
    while(!error && pixels)
    {
        std::this_thread::sleep_for(std::chrono::seconds(3));
        unsigned index;
        ULONG_PTR address;
        bool copied;
        {
            const std::lock_guard lock(surfaceMutex);
            if(!surface)
            {
                running = false;
                return;
            }
            address = reinterpret_cast<ULONG_PTR>(surface);
            index = nextDump++;
            // Guest page protection can change independently of allocation lifetime.
            copied = ReadProcessMemory(GetCurrentProcess(), surface, pixels.get(), FramebufferBytes, nullptr) != FALSE;
        }
        if(copied)
        {
            const auto path = directory / ("cxbx_frame" + std::to_string(index) + ".bmp");
            if(display::WriteBitmap(path, { pixels.get(), FramebufferBytes }, FramebufferWidth, FramebufferHeight, display::RowOrder::TopDown))
            {
                std::printf("EmuKrnl: dumped framebuffer 0x%.08lX -> %ls\n", static_cast<ULONG>(address), path.c_str());
            }
        }
        if(index + 1 == budget)
            break;
    }
    const std::lock_guard lock(surfaceMutex);
    running = false;
    surface = nullptr;
    return;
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
        std::printf("EmuKrnl: could not start framebuffer dump\n");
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
