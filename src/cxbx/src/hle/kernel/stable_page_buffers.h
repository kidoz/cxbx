// SPDX-License-Identifier: MIT
#pragma once

#include "page_reservation.h"

#include <list>
#include <new>

namespace cxbx::kernel
{
// Titles can retain an earlier audio lock or GPU instance pointer after
// requesting a larger buffer. Keep all generations until teardown. The
// caller serializes access and can use nullptr as a single owner.
class StablePageBuffers
{
  public:
    [[nodiscard]] std::byte* Acquire(const void* owner, std::size_t bytes) noexcept
    {
        constexpr auto page = kernel::page::Size;
        constexpr std::size_t minimum = 64 * 1024;
        if(bytes > (UINT32_MAX & ~(page - 1)) - page)
        {
            return nullptr;
        }
        for(const auto& block : blocks)
        {
            if(block.owner == owner && block.pages.Size() - page >= bytes)
            {
                return block.pages.Base();
            }
        }
        const auto capacity = bytes < minimum ? minimum : (bytes + page - 1) & ~(page - 1);
        try
        {
            blocks.emplace_front();
        }
        catch(const std::bad_alloc&)
        {
            return nullptr;
        }
        auto& block = blocks.front();
        // Leave the last page inaccessible even when the payload grows.
        if(!block.pages.Reserve(capacity + page) || !block.pages.Commit(0, capacity, kernel::page::ReadWrite))
        {
            blocks.pop_front();
            return nullptr;
        }
        block.owner = owner;
        return block.pages.Base();
    }

  private:
    struct Block
    {
        const void* owner{};
        PageReservation pages;
    };
    std::list<Block> blocks;
};
} // namespace cxbx::kernel
