// SPDX-License-Identifier: MIT
#include "guest_clock.h"
#include "guest_interrupt.h"

#ifdef _WIN32
#include "win32/native_timer.h"
#include <windows.h>
#endif

#include <cstdio>

using namespace cxbx::kernel;
using namespace std::chrono_literals;

namespace
{
bool TestInterrupts()
{
    static_assert(InterruptVector(3) == 0x33 && InterruptIrql(3) == 23);
    static_assert(BusLevel(0x36) == 6 && BusLevel(6) == 6);
    static_assert(InterruptVector(27) == 0);
    InterruptSlot<int> slot;
    return !slot.Connect(0) && slot.Connect(1) && !slot.Connect(1) && !slot.Connect(2) &&
           !slot.Disconnect(2) && slot.object == 1 && slot.Disconnect(1) && !slot.Disconnect(1) &&
           slot.Connect(2);
}

bool TestDpcs()
{
    DpcQueue<int> queue;
    const auto owner = std::this_thread::get_id();
    if(!queue.Insert(1, owner) || queue.Insert(1) || !queue.Insert(2) || !queue.Insert(3, owner) ||
       queue.Take(DispatchLevel, false, owner) || queue.Take(0, true, owner))
    {
        return false;
    }
    return queue.Take(0, false) == 2 && !queue.Take(0, false) && queue.Take(0, false, owner) == 1 &&
           queue.Insert(1, owner) && queue.Take(0, false, owner) == 3 && queue.Remove(1) &&
           !queue.Remove(1) && !queue.Take(0, false, owner);
}

bool TestTimers()
{
    TimerQueue<int, int> timers;
    const Deadline now = Deadline{} + 1s;
    for(int i = 1; i <= 100; ++i)
    {
        if(timers.Arm(i, 0, now + std::chrono::milliseconds(i), 0))
        {
            return false;
        }
    }
    if(!timers.Arm(100, 8, now, 10) || timers.Take(now).callback != 8 || timers.Take(now).timer ||
       !timers.Cancel(100) || timers.Cancel(100))
    {
        return false;
    }
    for(int i = 1; i < 100; ++i)
    {
        if(timers.Take(now + 1s).timer != i)
        {
            return false;
        }
    }
    return !timers.Arm(1, 4, now, 5) && timers.Take(now).period == 5 && timers.Next() == now + 5ms &&
           !timers.Take(now + 4ms).timer && timers.Take(now + 5ms).callback == 4 &&
           timers.Arm(1, 0, now + 6ms, 0) && timers.Take(now + 6ms).timer == 1 &&
           timers.Next() == (Deadline::max)();
}

#ifdef _WIN32
bool TestNativeTimer(bool manual)
{
    const auto timer = cxbx::platform::NativeTimer::Create(manual);
    if(!timer.handle)
    {
        return false;
    }
    const bool ok = timer.Set(-10000, 0, nullptr, nullptr) &&
                    WaitForSingleObject(timer.handle, 2000) == WAIT_OBJECT_0 &&
                    WaitForSingleObject(timer.handle, 0) == (manual ? WAIT_OBJECT_0 : WAIT_TIMEOUT) &&
                    timer.Set(-100000000, 20, nullptr, nullptr) && timer.Cancel() &&
                    WaitForSingleObject(timer.handle, 0) == WAIT_TIMEOUT;
    return CloseHandle(timer.handle) && ok;
}
#endif
} // namespace

int main()
{
    if(!TestInterrupts() || !TestDpcs() || !TestTimers())
    {
        std::puts("Guest interrupt, DPC or timer queue failed");
        return 1;
    }
#ifdef _WIN32
    if(!TestNativeTimer(true) || !TestNativeTimer(false))
    {
        std::puts("Native timer failed");
        return 1;
    }
#endif
    return 0;
}
