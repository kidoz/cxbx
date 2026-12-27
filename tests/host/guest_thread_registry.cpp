// SPDX-License-Identifier: MIT
#include "guest_thread_registry.h"

#include <semaphore>
#include <thread>

int main()
{
    cxbx::kernel::GuestThreadRegistry registry;
    constexpr std::uint32_t id = 17;
    std::binary_semaphore ready(0);
    const auto worker = [&]
    {
        std::unique_lock lock(registry.mutex);
        registry.RegisterLocked(id, 0);
        auto& current = registry.ObserveLocked(id, 5);
        current.BaseIncrement = 3;
        ready.release();
        current.SuspendSelf(lock);
        registry.RetireLocked(id);
    };

    std::thread thread(worker);
    ready.acquire();
    bool valid = true;
    {
        const std::lock_guard lock(registry.mutex);
        // Other registrations must preserve the parked thread's wait state.
        registry.RegisterLocked(23, 1);
        auto& alias = registry.ObserveLocked(id, 7);
        valid = registry.LiveCountLocked() == 2 && registry.FindLocked(id) == &alias &&
                alias.BaseIncrement == 3 && alias.LogicalCount == 1 && alias.HostCount == 0;
        registry.RetireLocked(23);
        alias.Resume([]
                     { return false; });
    }
    thread.join();

    const std::lock_guard lock(registry.mutex);
    if(!valid || registry.FindLocked(id) || registry.LiveCountLocked() != 0)
    {
        return 1;
    }
    auto& observed = registry.ObserveLocked(id, 2);
    if(registry.LiveCountLocked() != 0 || observed.LogicalCount != 2 || observed.HostCount != 2)
    {
        return 2;
    }
    observed.BaseIncrement = 5;
    registry.RegisterLocked(id, 1);
    const auto* reused = registry.FindLocked(id);
    if(!reused || reused->BaseIncrement != 0 || reused->LogicalCount != 1 ||
       reused->HostCount != 1 || registry.LiveCountLocked() != 1)
    {
        return 3;
    }
    registry.RegisterLocked(id, 0);
    auto& parked = *registry.FindLocked(id);
    parked.DeferUntilYield(37);
    registry.YieldLocked(23);
    if(!parked.Pending())
    {
        return 4;
    }
    registry.RetireLocked(37);
    if(parked.Pending())
    {
        return 5;
    }
    return 0;
}
