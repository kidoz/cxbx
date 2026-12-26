// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_SYSTEM_MEMORY_H
#define CXBX_KERNEL_SYSTEM_MEMORY_H

#include "core/system_memory_arena.h"
#include "page_reservation.h"

#include <array>
#include <mutex>

namespace cxbx::kernel
{
// One instance per guest session. The Windows runtime asks for an identity
// mapping. A translated host can place the same guest range anywhere.
class SystemMemory
{
  public:
    static constexpr auto Base = core::SystemMemoryBase;
    static constexpr auto Capacity = core::SystemMemoryLimit - Base;
    static constexpr std::size_t MaxAllocations = 128;
    struct Statistics
    {
        std::uint32_t committed = 0;
        std::uint32_t reserved = 0;
        std::uint32_t count = 0;
    };

    [[nodiscard]] bool Reserve(void* exact = nullptr, ReservationSource source = ReservationSource::Runtime);
    [[nodiscard]] std::uint32_t Allocate(std::uint32_t bytes, std::uint32_t protection);
    [[nodiscard]] std::uint32_t Free(std::uint32_t address, std::uint32_t bytes);
    [[nodiscard]] bool Protect(std::uint32_t address, std::uint32_t bytes, std::uint32_t protection,
                               std::uint32_t& previous);
    [[nodiscard]] std::uint32_t Protection(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t Remaining(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t FromPhysical(std::uint32_t address, std::uint32_t bytes) const;
    [[nodiscard]] Statistics Stats() const;
    [[nodiscard]] bool Owns(std::uint32_t address) const;
    // The guest must keep the allocation alive and accessible while using the result.
    [[nodiscard]] std::byte* Translate(std::uint32_t address, std::size_t bytes, MemoryAccess access) const;

  private:
    struct Allocation
    {
        std::uint32_t address = 0;
        std::uint32_t size = 0;
    };

    mutable std::mutex mutex;
    PageReservation mapping;
    std::array<Allocation, MaxAllocations> allocations{};
    Statistics stats;
};

// Kernel stacks grow down from the end of their reservation. The lowest
// page is committed but inaccessible, as in the original guest layout.
class KernelStacks
{
  public:
    [[nodiscard]] std::byte* Create(std::uint32_t bytes);
    [[nodiscard]] bool Remove(void* top, void* limit);
    [[nodiscard]] std::uint32_t CommittedBytes() const;

  private:
    mutable std::mutex mutex;
    std::array<PageReservation, 64> stacks;
};
} // namespace cxbx::kernel

#endif // CXBX_KERNEL_SYSTEM_MEMORY_H
