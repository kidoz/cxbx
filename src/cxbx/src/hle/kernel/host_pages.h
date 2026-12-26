// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_HOST_PAGES_H
#define CXBX_KERNEL_HOST_PAGES_H

#include "page_reservation.h"

namespace cxbx::kernel::host
{
std::byte* ReservePages(std::size_t bytes, void* exact, ReservationSource source);
bool ReleasePages(void* base, std::size_t bytes);
bool CommitPages(void* address, std::size_t bytes, std::uint32_t protection);
bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection);
bool DecommitPages(void* address, std::size_t bytes);
} // namespace cxbx::kernel::host

#endif // CXBX_KERNEL_HOST_PAGES_H
