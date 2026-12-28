// SPDX-License-Identifier: MIT
#include "system_memory.h"
#include "core/xbox_memory.h"

namespace cxbx::kernel
{
bool SystemMemory::Reserve(void* exact, ReservationSource source)
{
    const std::lock_guard lock(mutex);
    return mapping.Reserve(Capacity, exact, source);
}

bool SystemMemory::Owns(std::uint32_t address) const
{
    if(address - Base >= Capacity)
        return false;
    const std::lock_guard lock(mutex);
    return mapping.Base() != nullptr;
}

std::uint32_t SystemMemory::Allocate(std::uint32_t bytes, std::uint32_t protection)
{
    const std::lock_guard lock(mutex);
    if(!bytes || bytes > Capacity - stats.reserved)
        return 0;
    constexpr std::uint32_t mask = page::Size - 1;
    const auto size = (bytes + mask) & ~mask;
    for(auto& slot : allocations)
    {
        if(slot.size)
            continue;
        // Preserve the guest's monotonic addresses even when recycling slots.
        if(!mapping.Commit(stats.reserved, size, protection))
            return 0;
        slot = { Base + stats.reserved, size };
        stats.reserved += size;
        stats.committed += size;
        ++stats.count;
        return slot.address;
    }
    return 0;
}

std::uint32_t SystemMemory::Free(std::uint32_t address, std::uint32_t bytes)
{
    const std::lock_guard lock(mutex);
    for(auto& slot : allocations)
    {
        if(!slot.size || slot.address != address)
            continue;
        // Zero asks for the whole allocation. An explicit size must round
        // to that same extent so a bad request cannot retire its neighbour.
        if(bytes && (bytes > slot.size || bytes <= slot.size - page::Size))
            return 0;
        if(!mapping.Decommit(address - Base, slot.size))
            return 0;
        const auto count = slot.size / page::Size;
        stats.committed -= slot.size;
        --stats.count;
        slot = {};
        return static_cast<std::uint32_t>(count);
    }
    return 0;
}

bool SystemMemory::Protect(std::uint32_t address, std::uint32_t bytes, std::uint32_t protection,
                           std::uint32_t& previous)
{
    const std::lock_guard lock(mutex);
    return mapping.Protect(address - Base, bytes, protection, previous);
}

std::uint32_t SystemMemory::Protection(std::uint32_t address) const
{
    const std::lock_guard lock(mutex);
    return mapping.Protection(address - Base);
}

std::uint32_t SystemMemory::Remaining(std::uint32_t address) const
{
    const std::lock_guard lock(mutex);
    for(const auto& slot : allocations)
    {
        const auto offset = address - slot.address;
        if(offset < slot.size)
            return slot.size - offset;
    }
    return 0;
}

std::uint32_t SystemMemory::FromPhysical(std::uint32_t address, std::uint32_t bytes) const
{
    if(!bytes || address != XboxPhysicalAddress(address))
        return 0;
    const std::lock_guard lock(mutex);
    for(const auto& slot : allocations)
    {
        std::size_t offset = 0;
        if(slot.size && XboxPhysicalSpanOffset(address, XboxPhysicalAddress(slot.address), slot.size, bytes, offset))
            return slot.address + static_cast<std::uint32_t>(offset);
    }
    return 0;
}

SystemMemory::Statistics SystemMemory::Stats() const
{
    const std::lock_guard lock(mutex);
    return stats;
}

std::byte* SystemMemory::Translate(std::uint32_t address, std::size_t bytes, MemoryAccess access) const
{
    const std::lock_guard lock(mutex);
    return mapping.Translate(address - Base, bytes, access);
}

// Titles switch ESP directly to these stacks. Host exception dispatch and
// the MMIO handler share the guest stack and can exceed a 16 KiB request.
// Keep the guard below the extra space and report only guest pages.
static constexpr std::uint32_t HostStackBytes = 64 * 1024;

std::byte* KernelStacks::Create(std::uint32_t bytes)
{
    if(!bytes || bytes > UINT32_MAX - HostStackBytes - (2 * page::Size - 1))
        return nullptr;
    const auto size = HostStackBytes + ((bytes - 1) / page::Size + 2) * page::Size;
    const std::lock_guard lock(mutex);
    for(auto& stack : stacks)
    {
        if(stack.Base())
            continue;
        if(!stack.Reserve(size))
            return nullptr;
        if(!stack.Commit(0, page::Size, page::NoAccess) ||
           !stack.Commit(page::Size, size - page::Size, page::ReadWrite))
        {
            (void)stack.Release();
            return nullptr;
        }
        return stack.Base() + size;
    }
    return nullptr;
}

bool KernelStacks::Remove(void* top, void* limit)
{
    const std::lock_guard lock(mutex);
    for(auto& stack : stacks)
    {
        if(!stack.Base())
            continue;
        const auto offset = reinterpret_cast<std::uintptr_t>(limit) - reinterpret_cast<std::uintptr_t>(stack.Base());
        if(top == stack.Base() + stack.Size() || offset < stack.Size())
            return stack.Release();
    }
    return false;
}

std::uint32_t KernelStacks::CommittedBytes() const
{
    const std::lock_guard lock(mutex);
    std::uint32_t total = 0;
    for(const auto& stack : stacks)
        if(stack.Base())
            total += static_cast<std::uint32_t>(stack.Size()) - HostStackBytes;
    return total;
}
} // namespace cxbx::kernel
