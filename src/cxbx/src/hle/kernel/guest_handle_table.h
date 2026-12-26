// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_GUEST_HANDLE_TABLE_H
#define CXBX_KERNEL_GUEST_HANDLE_TABLE_H

#include <cstdint>
#include <map>
#include <memory>
#include <utility>

namespace cxbx::kernel
{
// The object manager holds its own mutex around a whole transaction, including
// publication, object header updates and acquisition of a complete wait set.
template <class Resource, std::uint32_t First = 0x40000000, std::uint32_t End = 0x80000000>
class GuestHandleTable
{
  public:
    using Id = std::uint32_t;
    struct Entry
    {
        std::shared_ptr<Resource> resource;
        void* object = nullptr;
        bool published = true;
    };

    // Leave the low bits for file completion flags and the high bit for
    // kernel pointers. The adapter reserves this range for synchronization.
    static bool ContainsId(Id id) { return id >= first && id < end; }

    Id Insert(Entry entry)
    {
        if(!entry.resource)
            return 0;
        const auto start = next;
        do
        {
            const auto id = next;
            next = next + 4 == end ? first : next + 4;
            if(entries.try_emplace(id, std::move(entry)).second)
                return id;
        } while(next != start);
        return 0;
    }

    const Entry* Find(Id id, bool allowPrivate = false) const
    {
        const auto it = entries.find(id);
        return it != entries.end() && (it->second.published || allowPrivate) ? &it->second : nullptr;
    }

    std::shared_ptr<Resource> Pin(Id id) const
    {
        const auto* entry = Find(id);
        return entry ? entry->resource : nullptr;
    }

    Entry Remove(Id id)
    {
        auto node = entries.extract(id);
        return node.empty() ? Entry{} : std::move(node.mapped());
    }

    Id Duplicate(Id id, bool closeSource)
    {
        const auto* entry = Find(id);
        if(!entry)
            return 0;
        if(!closeSource)
            return Insert(*entry);

        // A transfer cannot fail for lack of space. Keep the same ownership
        // and object header count but invalidate the old number immediately.
        auto node = entries.extract(id);
        do
        {
            node.key() = next;
            next = next + 4 == end ? first : next + 4;
        } while(entries.contains(node.key()));
        return entries.insert(std::move(node)).position->first;
    }

    Id PublishedCount() const
    {
        Id count = 0;
        for(const auto& [id, entry] : entries)
            count += entry.published;
        return count;
    }

  private:
    static_assert(First && First < End && (First | End) % 4 == 0);
    static constexpr Id first = First;
    static constexpr Id end = End;
    Id next = first;
    std::map<Id, Entry> entries;
};
} // namespace cxbx::kernel

#endif // CXBX_KERNEL_GUEST_HANDLE_TABLE_H
