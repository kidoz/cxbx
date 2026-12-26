// SPDX-License-Identifier: MIT
#include "core/detached_thread.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
bool Run()
{
    struct Completion
    {
        std::mutex mutex;
        std::condition_variable changed;
        bool done = false;
    };
    auto completion = std::make_shared<Completion>();
    auto signal = [completion](void* context)
    {
        const std::lock_guard lock(completion->mutex);
        completion->done = context == completion.get();
        completion->changed.notify_one();
    };
    if(!cxbx::platform::StartDetachedThread(signal, completion.get()))
    {
        return false;
    }
    std::unique_lock lock(completion->mutex);
    return completion->changed.wait_for(lock, std::chrono::seconds(5), [&]
                                        { return completion->done; });
}
} // namespace

int main()
{
    if(!Run())
    {
        return 1;
    }
#ifdef _WIN32
    // Warm up the runtime before counting handles, including under ASan.
    DWORD before = 0, after = 0;
    if(!GetProcessHandleCount(GetCurrentProcess(), &before))
    {
        return 2;
    }
#endif
    for(int i = 0; i < 64; ++i)
    {
        if(!Run())
        {
            return 3;
        }
    }
#ifdef _WIN32
    if(!GetProcessHandleCount(GetCurrentProcess(), &after) || after > before)
    {
        return 4;
    }
#endif
    return 0;
}
