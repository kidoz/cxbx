// SPDX-License-Identifier: MIT
#include "guest_thread_registry.h"

namespace cxbx::kernel
{
void GuestThreadRegistry::RegisterLocked(std::uint32_t id, std::uint32_t count)
{
    // A recycled ID starts with no priority or suspension history.
    entries.erase(id);
    entries.try_emplace(id, count, true);
}

void GuestThreadRegistry::YieldLocked(std::uint32_t id)
{
    for(auto& entry : entries)
    {
        entry.second.ReleaseTurn(id);
    }
}

void GuestThreadRegistry::RetireLocked(std::uint32_t id)
{
    YieldLocked(id);
    entries.erase(id);
}

GuestThreadState* GuestThreadRegistry::FindLocked(std::uint32_t id)
{
    const auto entry = entries.find(id);
    return entry == entries.end() ? nullptr : &entry->second;
}

GuestThreadState& GuestThreadRegistry::ObserveLocked(std::uint32_t id, std::uint32_t hostCount)
{
    // A handle can outlive its guest thread. Looking it up must not revive it.
    return entries.try_emplace(id, hostCount, false).first->second;
}

std::uint32_t GuestThreadRegistry::LiveCountLocked() const
{
    std::uint32_t count = 0;
    for(const auto& [id, state] : entries)
    {
        count += state.LiveGuest;
    }
    return count;
}
} // namespace cxbx::kernel
