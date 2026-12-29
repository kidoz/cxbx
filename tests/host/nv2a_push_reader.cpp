// SPDX-License-Identifier: MIT
#include "nv2a_push_reader.h"
#include "page_reservation.h"
#include "physical_map.h"

// Only exercise the host-backed ring. Unmapped and physical fallback
// reads must never supply a word or a span to the packet decoder.
bool EmuTryReadHost(ULONG, void*, ULONG, bool)
{
    return false;
}

bool EmuIsPhysicalMapAddress(ULONG)
{
    return false;
}

bool EmuReadPhysicalMap(ULONG, ULONG, ULONG*)
{
    return false;
}

int main()
{
    using namespace cxbx::kernel;
    constexpr ULONG bytes = page::Size;
    PageReservation pages;
    if(!pages.Allocate(3 * bytes, page::ReadWrite))
        return 1;
    const auto base = reinterpret_cast<ULONG>(pages.Base());
    const ULONG get = base + bytes - 4;
    const ULONG put = get + 12;
    auto* words = reinterpret_cast<ULONG*>(get);
    words[0] = 1;
    words[1] = 2;
    words[2] = 3;
    cxbx::nv2a::PushReader ring, external;
    ULONG word = 0, remaining = 0;
    const auto read = [&](auto& reader, ULONG address)
    {
        return reader.Read(true, 0, address, UINT32_MAX, address, word, remaining);
    };
    ring.PrepareRing(get, put);
    if(!read(ring, get) || word != 1 || remaining != 8 || !read(external, base))
        return 2;
    // The returned range stops at PUT and sees new words after a callback.
    words[1] = 42;
    if(!read(ring, get + 4) || word != 42 || remaining != 4 ||
       !read(ring, get + 8) || word != 3 || remaining)
        return 3;

    std::uint32_t previous{};
    if(!pages.Protect(bytes, bytes, page::NoAccess, previous))
        return 4;
    // Failed validation must drop the old span, even with readable pages
    // on either side. The last valid word cannot batch into the gap.
    ring.PrepareRing(get, base + 2 * bytes + 4);
    if(!read(ring, get) || word != 1 || remaining || read(ring, get + 4) || remaining)
        return 5;
    ring.PrepareRing(put, get);
    if(!read(ring, get) || remaining || ring.Read(false, 0, get, UINT32_MAX, get, word, remaining) || remaining)
        return 6;
    return 0;
}
