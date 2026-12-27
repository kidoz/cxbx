// SPDX-License-Identifier: MIT
#include "page_reservation.h"
#include "host_pages.h"

#include <algorithm>
#include <new>
#include <utility>

namespace cxbx::kernel
{
PageReservation::~PageReservation()
{
    (void)Release();
}

bool PageReservation::Reserve(std::size_t bytes, void* exact, ReservationSource source)
{
    const auto address = reinterpret_cast<std::uintptr_t>(exact);
    if(source != ReservationSource::Runtime && source != ReservationSource::Launcher)
        return false;
    if(base || !bytes || bytes % page::Size || address % page::Size ||
       bytes > UINT32_MAX || bytes > UINTPTR_MAX - address)
        return false;

    // Allocate bookkeeping first. A failed setup must never take ownership
    // of an existing reservation, even briefly.
    std::unique_ptr<std::uint16_t[]> states(new(std::nothrow) std::uint16_t[bytes / page::Size]{});
    if(!states)
        return false;
    base = host::ReservePages(bytes, exact, source);
    if(!base)
        return false;
    pages = std::move(states);
    size = bytes;
    return true;
}

bool PageReservation::Allocate(std::size_t bytes, std::uint32_t protection)
{
    if(!bytes || bytes > UINT32_MAX - (page::Size - 1) || !page::ValidProtection(protection))
    {
        return false;
    }
    const auto rounded = (bytes + page::Size - 1) & ~(page::Size - 1);
    if(!Reserve(rounded))
    {
        return false;
    }
    if(!Commit(0, rounded, protection))
    {
        (void)Release();
        return false;
    }
    return true;
}

bool PageReservation::Release()
{
    if(base && !host::ReleasePages(base, size))
        return false;
    base = nullptr;
    size = 0;
    pages.reset();
    return true;
}

bool PageReservation::Contains(std::size_t offset, std::size_t bytes) const
{
    return bytes && offset < size && bytes <= size - offset;
}

bool PageReservation::Commit(std::size_t offset, std::size_t bytes, std::uint32_t protection)
{
    if(!Contains(offset, bytes) || offset % page::Size || bytes % page::Size ||
       !page::ValidProtection(protection))
        return false;
    auto* begin = pages.get() + offset / page::Size;
    auto* end = begin + bytes / page::Size;
    if(std::any_of(begin, end, [](auto state)
                   { return state != 0; }) ||
       !host::CommitPages(base + offset, bytes, protection))
        return false;
    std::fill(begin, end, static_cast<std::uint16_t>(protection));
    return true;
}

bool PageReservation::Decommit(std::size_t offset, std::size_t bytes)
{
    if(!Contains(offset, bytes) || offset % page::Size || bytes % page::Size ||
       !host::DecommitPages(base + offset, bytes))
        return false;
    std::fill_n(pages.get() + offset / page::Size, bytes / page::Size, 0);
    return true;
}

bool PageReservation::Protect(std::size_t offset, std::size_t bytes, std::uint32_t protection,
                              std::uint32_t& previous)
{
    if(!Contains(offset, bytes) || !page::ValidProtection(protection))
        return false;
    const auto first = offset / page::Size;
    const auto limit = (offset + bytes - 1) / page::Size + 1;
    auto* begin = pages.get() + first;
    auto* end = pages.get() + limit;
    if(std::find(begin, end, 0) != end ||
       !host::ProtectPages(base + first * page::Size, (limit - first) * page::Size, protection))
        return false;
    previous = *begin;
    std::fill(begin, end, static_cast<std::uint16_t>(protection));
    return true;
}

std::uint32_t PageReservation::Protection(std::size_t offset) const
{
    return offset < size ? pages[offset / page::Size] : 0;
}

std::byte* PageReservation::Translate(std::size_t offset, std::size_t bytes, MemoryAccess access) const
{
    if(!Contains(offset, bytes))
        return nullptr;
    const auto start = reinterpret_cast<std::uintptr_t>(base);
    const auto query = [&](std::uintptr_t address) -> MappedRegion
    {
        const auto flags = Protection(address - start) & page::AccessMask;
        if(!flags || flags == page::NoAccess || flags == page::Execute)
            return {};
        return { address - address % page::Size, page::Size,
                 flags == page::ReadWrite || flags == page::ExecuteReadWrite };
    };
    return IsMappedRange(start + offset, bytes, access, query) ? base + offset : nullptr;
}
} // namespace cxbx::kernel
