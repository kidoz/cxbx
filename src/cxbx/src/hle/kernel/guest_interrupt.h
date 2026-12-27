// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <thread>
#include <vector>

namespace cxbx::kernel
{
inline constexpr std::uint8_t DispatchLevel = 2;
inline constexpr std::uint32_t InterruptBase = 0x30;
inline constexpr std::uint32_t HighestInterruptLevel = 0x1a;
inline constexpr std::uint32_t InterruptSlots = 16;

constexpr std::uint32_t InterruptVector(std::uint32_t level)
{
    return level <= HighestInterruptLevel ? InterruptBase + level : 0;
}

constexpr std::uint32_t BusLevel(std::uint32_t vector)
{
    return vector >= InterruptBase ? vector - InterruptBase : vector;
}

constexpr std::uint8_t InterruptIrql(std::uint32_t level)
{
    return level <= HighestInterruptLevel ? static_cast<std::uint8_t>(HighestInterruptLevel - level) : 0;
}

// The native backend serializes each slot with its ISR and synchronize
// callbacks. The translated runner already executes on a single CPU.
template <class Key>
struct InterruptSlot
{
    Key object{};

    bool Connect(Key key)
    {
        if(!key || object)
        {
            return false;
        }
        object = key;
        return true;
    }

    bool Disconnect(Key key)
    {
        if(!key || object != key)
        {
            return false;
        }
        object = {};
        return true;
    }
};

// Native workers have independent IRQL windows. A lower on one worker
// must not drain another worker's queue. The translator has one owner.
template <class Key>
class DpcQueue
{
  public:
    bool Insert(Key key, std::thread::id owner = {})
    {
        if(!key || std::ranges::find(entries, key, &Entry::key) != entries.end())
        {
            return false;
        }
        entries.push_back({ key, owner });
        return true;
    }

    bool Remove(Key key)
    {
        const auto it = std::ranges::find(entries, key, &Entry::key);
        if(it == entries.end())
        {
            return false;
        }
        entries.erase(it);
        return true;
    }

    bool Empty() const { return entries.empty(); }

    Key Take(std::uint8_t irql, bool executing, std::thread::id owner = {})
    {
        if(executing || irql >= DispatchLevel)
        {
            return {};
        }
        const auto it = std::ranges::find(entries, owner, &Entry::owner);
        if(it == entries.end())
        {
            return {};
        }
        const Key key = it->key;
        entries.erase(it);
        return key;
    }

  private:
    struct Entry
    {
        Key key;
        std::thread::id owner;
    };
    std::vector<Entry> entries;
};
} // namespace cxbx::kernel
