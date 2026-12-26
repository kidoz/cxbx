// What the kernel tells a title about the console it runs on: XboxHardwareInfo
// (kernel ordinal 322). The retail kernel fills it once, before any title
// runs, from its own file image and four facts it reads from the loader area,
// the NV2A and the MCPX.
//
// Evidence tags: `K` the kernel's boot code (the same instructions in the
// debug 5455 and the retail 5838 kernel), `R` a retail file or flash image,
// `X` the XDK headers or xemu's device model, `C` a choice the line explains.

#pragma once

#include <array>
#include <cstdint>

namespace cxbx::hw
{

// Bits of HardwareInfo::Flags. The kernel starts from the flags of its own
// file image and sets the rest at boot.
namespace hardware_flags
{

// X: XBOX_HW_FLAG_INTERNAL_USB_HUB of the XDK's Xbox.h.
inline constexpr std::uint32_t InternalUsbHub = 0x00000001u;
// X: XBOX_HW_FLAG_DEVKIT_KERNEL; only debug kernels carry it in their file.
inline constexpr std::uint32_t DevkitKernel = 0x00000002u;
// X: XBOX_HW_FLAG_ARCADE.
inline constexpr std::uint32_t Arcade = 0x00000008u;
// K: the loader byte of the flash header is 80h or later.
inline constexpr std::uint32_t LoaderByteAtLeast80 = 0x00000010u;
// K: the loader byte is below 80h and port 80CEh answers with bit 5 set.
inline constexpr std::uint32_t Port80CeBit5 = 0x00000020u;
// K: bits 26:25 of NV2A register 101000h are clear.
inline constexpr std::uint32_t FramebufferConfig0 = 0x00000040u;
// R: set in the file image of the retail 5838 and the debug 5455 kernel.
inline constexpr std::uint32_t KernelFile200 = 0x00000200u;
// K: the loader byte of the flash header is exactly 90h.
inline constexpr std::uint32_t LoaderByte90 = 0x00000400u;

} // namespace hardware_flags

// XboxHardwareInfo as the XDK's Xbox.h declares it.
struct HardwareInfo final
{
    std::uint32_t Flags;
    std::uint8_t GpuRevision;
    std::uint8_t McpRevision;
    std::array<std::uint8_t, 2> Reserved;
};

// What the kernel reads while it fills a HardwareInfo.
struct HardwareFacts final
{
    // Flags in the file image of the kernel.
    std::uint32_t KernelFileFlags;
    // The dword at physical FFF00078h, the flash header of the top bank. Its
    // low byte is the loader byte.
    std::uint32_t FlashHeader;
    // The byte port 80CEh answers.
    std::uint8_t Port80Ce;
    // The dword at NV2A FD101000h.
    std::uint32_t FramebufferBoot;
    // The byte at NV2A FD000000h, the low byte of the chip identification.
    std::uint8_t GpuId;
    // Revision byte of PCI bus 0, device 1, function 0 (register 08h).
    std::uint8_t McpRevision;
};

// The rule the kernel applies, in its order. The two revision bytes are
// stored whatever the flags are. A loader byte of 80h or later leaves port
// 80CEh unread.
[[nodiscard]] constexpr HardwareInfo HardwareInfoOf(HardwareFacts facts) noexcept
{
    HardwareInfo info{ facts.KernelFileFlags, facts.GpuId, facts.McpRevision, {} };

    const std::uint32_t loaderByte = facts.FlashHeader & 0xFFu;
    if(loaderByte >= 0x80u)
    {
        info.Flags |= hardware_flags::LoaderByteAtLeast80;
        if(loaderByte == 0x90u)
        {
            info.Flags |= hardware_flags::LoaderByte90;
        }
    }
    else if((facts.Port80Ce & 0x20u) != 0u)
    {
        info.Flags |= hardware_flags::Port80CeBit5;
    }

    if((facts.FramebufferBoot & 0x06000000u) == 0u)
    {
        info.Flags |= hardware_flags::FramebufferConfig0;
    }

    if(facts.McpRevision <= 0xB3u)
    {
        info.Flags |= hardware_flags::InternalUsbHub;
    }

    return info;
}

// The facts of the console this emulator presents.
[[nodiscard]] constexpr HardwareFacts DefaultHardwareFacts() noexcept
{
    HardwareFacts facts{};
    facts.KernelFileFlags = hardware_flags::KernelFile200; // R: the retail kernel the emulator names in XboxKrnlVersion
    facts.FlashHeader = 0x16CE0090u;                       // R: the 5838 flash image; 90h is the loader byte, 16CEh the kernel build
    facts.Port80Ce = 0u;                                   // not read: the loader byte is 80h or later
    facts.FramebufferBoot = 0u;                            // C: the NV2A model keeps register 101000h at its reset value; not measured on hardware
    facts.GpuId = 0xA1u;                                   // X: low byte of the NV_PMC_BOOT_0 value the NV2A model returns
    facts.McpRevision = 0xD1u;                             // X: the revision the PCI model gives bus 0, device 1, function 0
    return facts;
}

// XboxHardwareInfo of the console this emulator presents.
[[nodiscard]] constexpr HardwareInfo DefaultHardwareInfo() noexcept
{
    return HardwareInfoOf(DefaultHardwareFacts());
}

static_assert(DefaultHardwareInfo().Flags ==
                  hardware_flags::KernelFile200 |
              hardware_flags::LoaderByteAtLeast80 |
              hardware_flags::FramebufferConfig0 | hardware_flags::LoaderByte90);
static_assert(DefaultHardwareInfo().GpuRevision == 0xA1u);
static_assert(DefaultHardwareInfo().McpRevision == 0xD1u);

} // namespace cxbx::hw
