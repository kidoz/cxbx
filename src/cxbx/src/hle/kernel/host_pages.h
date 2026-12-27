// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_HOST_PAGES_H
#define CXBX_KERNEL_HOST_PAGES_H

#include "page_reservation.h"

namespace cxbx::kernel::host
{
// Supply a fixed identity mapping for a native guest surface. It remains
// owned by the guest process for the lifetime of that identity mapping.
bool BackGuestPages(void* address, std::size_t bytes) noexcept;
MappedRegion QueryRegion(std::uintptr_t address) noexcept;
bool ReadBytes(const void* source, void* destination, std::size_t bytes) noexcept;
// Standalone allocations have no page state table. Call ReleasePages
// with the same page-aligned length when the guest releases ownership.
std::byte* AllocatePages(std::size_t bytes, std::uint32_t protection);
std::byte* ReservePages(std::size_t bytes, void* exact, ReservationSource source);
bool ReleasePages(void* base, std::size_t bytes);
bool CommitPages(void* address, std::size_t bytes, std::uint32_t protection);
bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection, std::uint32_t* previous = nullptr);
bool FlushCode(void* address, std::size_t bytes) noexcept;
bool DecommitPages(void* address, std::size_t bytes);
} // namespace cxbx::kernel::host

#endif // CXBX_KERNEL_HOST_PAGES_H
