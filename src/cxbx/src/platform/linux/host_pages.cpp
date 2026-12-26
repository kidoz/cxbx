// SPDX-License-Identifier: MIT
#include "host_pages.h"

#include <sys/mman.h>
#include <unistd.h>

namespace cxbx::kernel::host
{
std::byte* ReservePages(std::size_t bytes, void* exact, ReservationSource source)
{
    // The Windows launcher is the only external reservation provider.
    if(source != ReservationSource::Runtime || sysconf(_SC_PAGESIZE) != page::Size)
        return nullptr;
    // A hint cannot displace an existing mapping. Require the exact result
    // for identity-mapped requests even on kernels without MAP_FIXED_NOREPLACE.
    void* mapping = mmap(exact, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if(mapping == MAP_FAILED)
        return nullptr;
    if(!mapping || (exact && mapping != exact))
    {
        munmap(mapping, bytes);
        return nullptr;
    }
    return static_cast<std::byte*>(mapping);
}

bool ReleasePages(void* base, std::size_t bytes)
{
    return munmap(base, bytes) == 0;
}

bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection)
{
    // Private anonymous mappings have no file backing for write-copy and
    // cannot select a hardware cache policy through mprotect.
    int flags = PROT_NONE;
    switch(protection)
    {
        case page::NoAccess: break;
        case page::ReadOnly: flags = PROT_READ; break;
        case page::ReadWrite: flags = PROT_READ | PROT_WRITE; break;
        case page::Execute: flags = PROT_EXEC; break;
        case page::ExecuteRead: flags = PROT_EXEC | PROT_READ; break;
        case page::ExecuteReadWrite: flags = PROT_EXEC | PROT_READ | PROT_WRITE; break;
        default: return false;
    }
    return mprotect(address, bytes, flags) == 0;
}

bool CommitPages(void* address, std::size_t bytes, std::uint32_t protection)
{
    return ProtectPages(address, bytes, protection);
}

bool DecommitPages(void* address, std::size_t bytes)
{
    // Replace only pages inside our own live reservation. This drops their
    // contents and restores PROT_NONE without opening a hole for another map.
    return mmap(address, bytes, PROT_NONE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == address;
}
} // namespace cxbx::kernel::host
