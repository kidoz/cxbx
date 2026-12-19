// How the retail kernel's HalReadWritePCISpace moves a buffer through PCI
// configuration cycles: the function a slot number names, and the width of
// each access.

#pragma once

#include <cstdint>

#include "hw/pci_config_space.h"

namespace cxbx::hal
{

// The function a PCI_SLOT_NUMBER names on a bus, as the NT PCI bus driver
// packs it: bits 4:0 the device, bits 7:5 the function.
[[nodiscard]] constexpr cxbx::pci::ConfigAddress DecodePciConfigAddress(
    std::uint32_t bus_number, std::uint32_t slot_number) noexcept
{
    return { bus_number & 0xFFu, slot_number & 0x1Fu,
             (slot_number >> 5) & 0x07u };
}

// Width, in bytes, of the next access of a transfer. The retail kernel
// indexes a fixed table with the low two bits of the register number and of
// the remaining length. A width never exceeds the remaining length.
[[nodiscard]] constexpr std::uint32_t NextPciConfigAccessWidth(
    std::uint32_t register_number, std::uint32_t length) noexcept
{
    constexpr std::uint32_t Widths[4][4] = {
        { 4u, 1u, 2u, 2u },
        { 1u, 1u, 1u, 1u },
        { 2u, 1u, 2u, 2u },
        { 1u, 1u, 1u, 1u },
    };
    return Widths[register_number & 3u][length & 3u];
}

// Moves `length` bytes between `buffer` and one function's configuration
// space the way the retail kernel does: no argument checking, register
// numbers past FFh continuing at 00h, the register number and the buffer
// advancing by each access.
inline void TransferPciConfigSpace(
    cxbx::pci::ConfigSpaceBus& bus, std::uint32_t bus_number,
    std::uint32_t slot_number, std::uint32_t register_number,
    std::uint8_t* buffer, std::uint32_t length, bool write) noexcept
{
    const cxbx::pci::ConfigAddress target =
        DecodePciConfigAddress(bus_number, slot_number);
    while(length != 0)
    {
        const std::uint32_t width =
            NextPciConfigAccessWidth(register_number, length);
        const std::uint32_t offset = register_number & 0xFFu;
        if(write)
        {
            std::uint32_t value = 0;
            for(std::uint32_t byte = 0; byte < width; ++byte)
            {
                value |= std::uint32_t{ buffer[byte] } << (8u * byte);
            }
            bus.Write(target, offset, width, value);
        }
        else
        {
            const std::uint32_t value = bus.Read(target, offset, width);
            for(std::uint32_t byte = 0; byte < width; ++byte)
            {
                buffer[byte] = static_cast<std::uint8_t>(value >> (8u * byte));
            }
        }
        register_number += width;
        buffer += width;
        length -= width;
    }
}

} // namespace cxbx::hal
