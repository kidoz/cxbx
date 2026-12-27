// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_PAGE_RESERVATION_H
#define CXBX_KERNEL_PAGE_RESERVATION_H

#include "mapped_range.h"

#include <memory>

namespace cxbx::kernel
{
// Xbox page protection bits, including the optional cache policy. Zero
// denotes a reserved page, distinct from a committed no-access page.
namespace page
{
inline constexpr std::size_t Size = 4096;
inline constexpr std::uint32_t NoAccess = 1;
inline constexpr std::uint32_t ReadOnly = 2;
inline constexpr std::uint32_t ReadWrite = 4;
inline constexpr std::uint32_t Execute = 16;
inline constexpr std::uint32_t ExecuteRead = 32;
inline constexpr std::uint32_t ExecuteReadWrite = 64;
inline constexpr std::uint32_t NoCache = 512;
inline constexpr std::uint32_t WriteCombine = 1024;
inline constexpr std::uint32_t AccessMask = 255;

constexpr bool ValidProtection(std::uint32_t protection)
{
    const auto access = protection & AccessMask;
    const auto cache = protection & ~AccessMask;
    return access && !(access & (access - 1)) &&
           (cache == 0 || cache == NoCache || cache == WriteCombine);
}
} // namespace page

enum class ReservationSource
{
    Runtime,
    Launcher
};

// One exclusive reservation. Synchronization belongs to the allocation owner.
// Offsets are relative to the mapping, never truncated host pointers.
class PageReservation
{
  public:
    PageReservation() = default;
    PageReservation(const PageReservation&) = delete;
    PageReservation& operator=(const PageReservation&) = delete;
    ~PageReservation();

    [[nodiscard]] bool Reserve(std::size_t bytes, void* exact = nullptr,
                               ReservationSource source = ReservationSource::Runtime);
    // Round a standalone byte count to pages and commit the entire mapping.
    [[nodiscard]] bool Allocate(std::size_t bytes, std::uint32_t protection);
    [[nodiscard]] bool Release();
    [[nodiscard]] bool Commit(std::size_t offset, std::size_t bytes, std::uint32_t protection);
    [[nodiscard]] bool Decommit(std::size_t offset, std::size_t bytes);
    [[nodiscard]] bool Protect(std::size_t offset, std::size_t bytes, std::uint32_t protection,
                               std::uint32_t& previous);
    [[nodiscard]] std::uint32_t Protection(std::size_t offset) const;
    [[nodiscard]] std::byte* Translate(std::size_t offset, std::size_t bytes, MemoryAccess access) const;
    [[nodiscard]] std::byte* Base() const { return base; }
    [[nodiscard]] std::size_t Size() const { return size; }

  private:
    bool Contains(std::size_t offset, std::size_t bytes) const;
    std::byte* base = nullptr;
    std::size_t size = 0;
    std::unique_ptr<std::uint16_t[]> pages;
};
} // namespace cxbx::kernel

#endif // CXBX_KERNEL_PAGE_RESERVATION_H
