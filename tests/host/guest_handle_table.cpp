// SPDX-License-Identifier: MIT
#include "guest_handle_table.h"

#include <atomic>
#include <mutex>
#include <semaphore>
#include <thread>
#include <cstdio>
#include <exception>

int main()
try
{
    using Table = cxbx::kernel::GuestHandleTable<int>;
    int object = 0;
    int native = 17;
    std::atomic<int> releases = 0;
    const auto close = [&](int*)
    { ++releases; };
    Table table;
    Table::Entry initial{ std::shared_ptr<int>(&native, close), &object };
    const auto first = table.Insert(std::move(initial));
    const auto alias = table.Duplicate(first, false);
    const auto retained = table.Insert({ table.Pin(first), nullptr, false });
    bool valid = Table::ContainsId(first) && first % 4 == 0 && alias != first &&
                 !table.Pin(retained) && !table.Find(retained) && table.Find(retained, true) &&
                 table.PublishedCount() == 2;
    const auto moved = table.Duplicate(alias, true);
    const auto* entry = table.Find(moved);
    valid = valid && entry && moved != alias && !table.Pin(alias) && !table.Duplicate(alias, false) &&
            entry->object == &object && table.Pin(moved) == table.Pin(first);
    table.Remove(first);
    table.Remove(retained);
    valid = valid && table.PublishedCount() == 1 && releases == 0;

    // A waiter owns a pin while another thread closes the last alias and
    // publishes an unrelated resource with the same simulated native value.
    std::binary_semaphore pinned(0), closed(0);
    std::mutex mutex;
    bool waiterValid = false;
    const auto wait = [&]
    {
        std::unique_lock lock(mutex);
        auto resource = table.Pin(moved);
        lock.unlock();
        pinned.release();
        closed.acquire();
        waiterValid = resource && *resource == 17;
    };
    std::thread waiter(wait);
    pinned.acquire();
    bool survived = false;
    {
        const std::lock_guard lock(mutex);
        table.Remove(moved);
        Table::Entry replacement{ std::shared_ptr<int>(&native, close) };
        const auto next = table.Insert(std::move(replacement));
        survived = releases == 0 && !table.Pin(moved) && next != moved &&
                   table.Pin(next).get() == &native && !table.Remove(moved).resource;
        table.Remove(next);
        survived = survived && releases == 1;
    }
    closed.release();
    waiter.join();
    return valid && survived && waiterValid && releases == 2 && !table.PublishedCount() ? 0 : 1;
}
catch(const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 10;
}
