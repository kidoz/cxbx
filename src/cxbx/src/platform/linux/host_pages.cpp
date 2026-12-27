// SPDX-License-Identifier: MIT
#include "host_pages.h"

#include <sys/mman.h>
#include <sys/uio.h>
#include <cinttypes>
#include <cstring>
#include <cstdio>
#include <unistd.h>

namespace cxbx::kernel::host
{
bool BackGuestPages(void* address, std::size_t bytes) noexcept
{
    // Do not change protections on an unrelated mapping at the requested
    // address. The translated runner manages its own reservations.
    const auto start = reinterpret_cast<std::uintptr_t>(address);
    const auto offset = start % page::Size;
    if(!start || !bytes || bytes > UINTPTR_MAX - start || start <= offset)
    {
        return false;
    }
    auto* base = reinterpret_cast<void*>(start - offset);
    auto* mapping = ReservePages(bytes + offset, base, ReservationSource::Runtime);
    if(!mapping)
    {
        return false;
    }
    if(!CommitPages(mapping, bytes + offset, page::ReadWrite))
    {
        ReleasePages(mapping, bytes + offset);
        return false;
    }
    return true;
}

MappedRegion QueryRegion(std::uintptr_t address) noexcept
{
    // Foreign-to-the-allocator host spans (e.g. a locked surface) can span
    // several mappings. The translated runner uses its own guest page table.
    auto* maps = std::fopen("/proc/self/maps", "r");
    if(!maps)
    {
        return {};
    }
    MappedRegion region{};
    char line[256];
    while(std::fgets(line, sizeof(line), maps))
    {
        std::uintptr_t first{}, limit{};
        char permissions[5]{};
        if(std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &first, &limit, permissions) == 3 && address < limit)
        {
            if(address >= first)
            {
                region = { first, limit - first, permissions[1] == 'w', permissions[2] == 'x', permissions[0] == 'r' };
            }
            break;
        }
        // A file name may extend past the fixed portion of a maps line.
        if(!std::strchr(line, '\n'))
        {
            int ch;
            do
            {
                ch = std::fgetc(maps);
            } while(ch != '\n' && ch != EOF);
        }
    }
    std::fclose(maps);
    return region;
}

bool ReadBytes(const void* source, void* destination, std::size_t bytes) noexcept
{
    // Ask the kernel to copy from our own mapping without installing a
    // process-wide fault handler or changing any page protections.
    iovec output{ destination, bytes };
    iovec input{ const_cast<void*>(source), bytes };
    const auto copied = process_vm_readv(getpid(), &output, 1, &input, 1, 0);
    return copied >= 0 && static_cast<std::size_t>(copied) == bytes;
}

std::byte* AllocatePages(std::size_t bytes, std::uint32_t protection)
{
    if(!bytes || bytes % page::Size || bytes > UINT32_MAX || !page::ValidProtection(protection))
    {
        return nullptr;
    }
    auto* base = ReservePages(bytes, nullptr, ReservationSource::Runtime);
    if(base && !CommitPages(base, bytes, protection))
    {
        ReleasePages(base, bytes);
        return nullptr;
    }
    return base;
}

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

bool ProtectPages(void* address, std::size_t bytes, std::uint32_t protection, std::uint32_t* previous)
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
    std::uint32_t old = page::NoAccess;
    if(previous)
    {
        const auto region = QueryRegion(reinterpret_cast<std::uintptr_t>(address));
        if(!region.size || (region.writable && !region.readable))
        {
            return false;
        }
        if(region.executable)
        {
            old = region.writable ? page::ExecuteReadWrite : region.readable ? page::ExecuteRead
                                                                             : page::Execute;
        }
        else if(region.readable)
        {
            old = region.writable ? page::ReadWrite : page::ReadOnly;
        }
    }
    if(mprotect(address, bytes, flags) != 0)
    {
        return false;
    }
    if(previous)
    {
        *previous = old;
    }
    return true;
}

bool FlushCode(void* address, std::size_t bytes) noexcept
{
    auto* begin = static_cast<char*>(address);
    __builtin___clear_cache(begin, begin + bytes);
    return true;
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
