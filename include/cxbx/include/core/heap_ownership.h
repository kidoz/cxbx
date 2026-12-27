// SPDX-License-Identifier: MIT
#pragma once

#include <mutex>
#include <new>
#include <unordered_map>

namespace cxbx
{
// Track allocations made by the guest heap API. Untracked pointers still
// go through host validation because titles can mix allocation paths.
class HeapOwnership
{
  public:
    void Track(void* heap, void* memory)
    {
        if(!memory)
        {
            return;
        }
        const std::lock_guard lock(mutex);
        try
        {
            owners.insert_or_assign(memory, heap);
        }
        catch(const std::bad_alloc&)
        {
            // The allocation already succeeded. Fall back to validation.
        }
    }

    bool Take(void* heap, void* memory)
    {
        if(!memory)
        {
            return true;
        }
        const std::lock_guard lock(mutex);
        const auto found = owners.find(memory);
        if(found == owners.end() || found->second != heap)
        {
            return false;
        }
        owners.erase(found);
        return true;
    }

  private:
    std::mutex mutex;
    std::unordered_map<void*, void*> owners;
};
} // namespace cxbx
