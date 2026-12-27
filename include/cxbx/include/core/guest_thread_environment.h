// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace cxbx::kernel
{
struct GuestThreadStart
{
    std::uint32_t entry, first, second, tlsBytes;

    constexpr auto Stack(std::uint32_t returnAddress) const
    {
        return std::array{ returnAddress, first, second };
    }
};

// The template starts with a 32-bit self pointer. Its first variable
// follows that word on a 16-byte boundary. A request without an image
// template is zeroed for the guest startup routine to initialize.
struct GuestTlsLayout
{
    std::uint32_t bytes;
    std::uint32_t stackOffset;
    bool selfPointer;

    static constexpr std::optional<GuestTlsLayout> Plan(std::uint32_t initialized,
                                                        std::uint32_t zeroFill,
                                                        std::uint32_t requested)
    {
        if(zeroFill > UINT32_MAX - initialized)
        {
            return std::nullopt;
        }
        const auto imageBytes = initialized + zeroFill;
        const auto minimum = imageBytes ? (std::max)(imageBytes, 4u) : 0u;
        const auto size = (std::max)(minimum, requested);
        if(size > UINT32_MAX - 15)
        {
            return std::nullopt;
        }
        return GuestTlsLayout{ size, requested, imageBytes != 0 };
    }

    static constexpr std::uint32_t Padding(std::uintptr_t base)
    {
        return (12u - static_cast<std::uint32_t>(base)) & 15u;
    }

    [[nodiscard]] bool Initialize(std::span<std::uint8_t> block, std::span<const std::uint8_t> initial,
                                  std::uint32_t address) const
    {
        if(block.size() < bytes || initial.size() > bytes ||
           (bytes && (!address || bytes > UINT32_MAX - address)) ||
           (selfPointer && bytes < sizeof(address)))
        {
            return false;
        }
        if(bytes)
        {
            std::copy(initial.begin(), initial.end(), block.begin());
            std::fill(block.begin() + initial.size(), block.begin() + bytes, 0);
            if(selfPointer)
            {
                std::memcpy(block.data(), &address, sizeof(address));
            }
        }
        return true;
    }
};

// The guest can inhibit immediate DPC dispatch through the KPCR overlay.
inline constexpr std::uint32_t DpcActiveOffset = 0x58;

// The fields shared by the Windows thread environment and the Xbox
// processor control region. All values are guest-width, including addresses.
struct FsSlots
{
    std::uint32_t selfPcr, prcb, irqlOrThreadId, currentThread, stackBase;
    std::uint32_t dpcActive{};
};

struct FsRoles
{
    FsSlots host{};
    FsSlots guest{};

    // A guest exception can skip the balancing switch. Determine the
    // current role from the live SelfPcr field on every transition.
    [[nodiscard]] constexpr bool IsGuest(std::uint32_t selfPcr) const
    {
        return selfPcr == guest.selfPcr;
    }

    [[nodiscard]] constexpr FsSlots Exchange(FsSlots live, bool separateIrql)
    {
        if(IsGuest(live.selfPcr))
        {
            guest = live;
            return host;
        }
        host = live;
        auto next = guest;
        // Guest entry starts at PASSIVE_LEVEL. With separate IRQL
        // emulation the shared slot retains the complete host thread ID.
        next.irqlOrThreadId = separateIrql ? host.irqlOrThreadId : guest.irqlOrThreadId & 0xffffff00u;
        return next;
    }
};
} // namespace cxbx::kernel
