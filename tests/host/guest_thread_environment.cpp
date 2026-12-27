// SPDX-License-Identifier: MIT
#include "core/guest_thread_environment.h"

namespace
{
using namespace cxbx::kernel;

constexpr GuestThreadStart Start{ 0x1234, 11, 22, 64 };
static_assert(Start.Stack(0xabcd) == std::array{ 0xabcdu, 11u, 22u });
static_assert(!GuestTlsLayout::Plan(UINT32_MAX, 1, 0));
static_assert(!GuestTlsLayout::Plan(0, 0, UINT32_MAX));

bool TestTemplate()
{
    constexpr auto layout = GuestTlsLayout::Plan(6, 2, 0);
    static_assert(layout && layout->bytes == 8 && layout->stackOffset == 0);
    constexpr std::array<std::uint8_t, 6> initial{ 1, 2, 3, 4, 42, 43 };
    for(std::uint32_t base = 0x1000; base < 0x1010; ++base)
    {
        const auto padding = GuestTlsLayout::Padding(base);
        const auto address = base + padding;
        std::array<std::uint8_t, 9> block;
        block.fill(0xcc);
        if(padding >= 16 || (address + 4) % 16 || !layout->Initialize(block, initial, address))
        {
            return false;
        }
        std::uint32_t self{};
        std::memcpy(&self, block.data(), sizeof(self));
        if(self != address || block[4] != 42 || block[5] != 43 || block[6] || block[7] || block[8] != 0xcc)
        {
            return false;
        }
    }
    std::array<std::uint8_t, 7> small{};
    std::array<std::uint8_t, 8> block{};
    return !layout->Initialize(small, initial, 0x100c) && !small[0] &&
           !layout->Initialize(block, initial, 0) &&
           !layout->Initialize(block, initial, 0xfffffffc) && !block[0];
}

bool TestWorker()
{
    constexpr auto empty = GuestTlsLayout::Plan(0, 0, 0);
    constexpr auto tiny = GuestTlsLayout::Plan(0, 1, 0);
    constexpr auto direct = GuestTlsLayout::Plan(0, 0, Start.tlsBytes);
    constexpr auto extended = GuestTlsLayout::Plan(8, 8, 32);
    static_assert(empty && !empty->bytes && !empty->selfPointer);
    static_assert(tiny && tiny->bytes == 4 && tiny->selfPointer);
    static_assert(extended && extended->bytes == 32 && extended->stackOffset == 32 && extended->selfPointer);
    static_assert(direct && direct->stackOffset == Start.tlsBytes && !direct->selfPointer);
    std::array<std::uint8_t, Start.tlsBytes> block;
    block.fill(0xcc);
    return empty->Initialize({}, {}, 0) && direct->Initialize(block, {}, 0x100c) &&
           block == decltype(block){} && !tiny->Initialize(block, block, 0x100c) &&
           tiny->Initialize(block, {}, 0x100c) && block[0] == 0x0c && block[1] == 0x10;
}

constexpr bool TestRoles(bool separate)
{
    FsRoles roles{ {}, { 6, 7, 0x12345678, 9, 10 } };
    FsSlots host{ 1, 2, 0x87654321, 4, 5, 0x1234 };
    for(unsigned i = 0; i < 10; ++i)
    {
        auto guest = roles.Exchange(host, separate);
        if(!roles.IsGuest(guest.selfPcr) || guest.prcb != 7 || guest.currentThread != 9 ||
           guest.stackBase != 10 + i || guest.dpcActive != i ||
           guest.irqlOrThreadId != (separate ? host.irqlOrThreadId : 0x12345600))
        {
            return false;
        }
        ++guest.stackBase;
        ++guest.dpcActive;
        guest.irqlOrThreadId |= 2;
        const auto restored = roles.Exchange(guest, separate);
        if(roles.IsGuest(restored.selfPcr) || restored.selfPcr != 1 || restored.prcb != 2 ||
           restored.irqlOrThreadId != host.irqlOrThreadId || restored.currentThread != 4 ||
           restored.stackBase != host.stackBase || restored.dpcActive != host.dpcActive)
        {
            return false;
        }
        ++host.stackBase;
    }
    // A skipped return leaves a host snapshot stale. The live PCR takes precedence.
    const auto first = roles.Exchange(host, separate);
    const auto second = roles.Exchange(host, separate);
    return first.selfPcr == second.selfPcr && roles.IsGuest(second.selfPcr);
}
static_assert(TestRoles(false) && TestRoles(true));
} // namespace

int main()
{
    return TestTemplate() && TestWorker() ? 0 : 1;
}
