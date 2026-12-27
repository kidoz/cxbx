// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace cxbx::kernel
{
inline constexpr std::uint32_t ObjectNameExists = 0x40000000;
inline constexpr std::uint32_t ObjectNameCollision = 0xc0000035;
inline constexpr std::uint32_t WrongObjectType = 0xc0000024;

enum class SyncKind
{
    Event,
    Semaphore,
    Mutant
};

constexpr bool ValidSemaphore(std::uint32_t initial, std::uint32_t maximum)
{
    return maximum && maximum <= INT32_MAX && initial <= maximum;
}

constexpr bool ValidWaitSet(std::uint32_t count, std::uint32_t mode)
{
    return count && count <= 64 && mode <= 1;
}

// The owner holds its handle lock across lookup and publication. A name
// never keeps the object alive after the last handle or wait pin expires.
template <class Object>
class GuestObjectNames
{
  public:
    std::shared_ptr<Object> Find(std::string_view name, std::uint32_t flags) const
    {
        if(!(flags & 0x40)) // OBJ_CASE_INSENSITIVE
        {
            const auto found = names.find(name);
            return found == names.end() ? nullptr : found->second.lock();
        }
        for(const auto& [key, weak] : names)
        {
            if(std::ranges::equal(key, name, {}, Upper, Upper))
            {
                if(auto object = weak.lock())
                {
                    return object;
                }
            }
        }
        return {};
    }

    std::uint32_t InsertOrOpen(std::string_view name, std::uint32_t flags, std::shared_ptr<Object>& object)
    {
        if(name.empty())
        {
            return 0;
        }
        std::erase_if(names, [](const auto& entry)
                      { return entry.second.expired(); });
        if(auto existing = Find(name, flags))
        {
            if(!(flags & 0x80)) // OBJ_OPENIF
            {
                return ObjectNameCollision;
            }
            if(existing->kind != object->kind)
            {
                return WrongObjectType;
            }
            object = std::move(existing);
            return ObjectNameExists;
        }
        names.emplace(name, object);
        return 0;
    }

  private:
    static int Upper(char value)
    {
        return value >= 'a' && value <= 'z' ? value - 'a' + 'A' : value;
    }

    std::map<std::string, std::weak_ptr<Object>, std::less<>> names;
};
} // namespace cxbx::kernel
