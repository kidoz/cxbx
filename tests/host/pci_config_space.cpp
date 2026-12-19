// Host coverage for the boot-time PCI configuration space behind
// HalReadWritePCISpace: the state each function boots with, the cycle rules
// of present and absent functions, and the retail kernel's buffer transfer.
// Links the production archive. It says nothing about the kernel thunk, the
// guest ABI, or the devices behind the registers.
#include "hw/pci_config_space.h"
#include "pci_config_transfer.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

namespace
{

using cxbx::hal::DecodePciConfigAddress;
using cxbx::hal::NextPciConfigAccessWidth;
using cxbx::hal::TransferPciConfigSpace;
using cxbx::pci::ConfigAddress;
using cxbx::pci::ConfigSpaceBus;

constexpr ConfigAddress kHostBridge{ 0u, 0u, 0u };
constexpr ConfigAddress kHostBridge3{ 0u, 0u, 3u };
constexpr ConfigAddress kMcpxIsaBridge{ 0u, 1u, 0u };
constexpr ConfigAddress kMcpxSmbus{ 0u, 1u, 1u };
constexpr ConfigAddress kOhciUsb0{ 0u, 2u, 0u };
constexpr ConfigAddress kOhciUsb1{ 0u, 3u, 0u };
constexpr ConfigAddress kEthernet{ 0u, 4u, 0u };
constexpr ConfigAddress kApu{ 0u, 5u, 0u };
constexpr ConfigAddress kAci{ 0u, 6u, 0u };
constexpr ConfigAddress kIde{ 0u, 9u, 0u };
constexpr ConfigAddress kAgpBridge{ 0u, 30u, 0u };
constexpr ConfigAddress kNv2a{ 1u, 0u, 0u };

bool ExpectEqual(std::uint32_t actual, std::uint32_t expected,
                 const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected 0x%08X, got 0x%08X\n", message,
                 expected, actual);
    return false;
}

bool ExpectBytes(const std::uint8_t* actual, const std::uint8_t* expected,
                 std::size_t count, const char* message) noexcept
{
    if(std::memcmp(actual, expected, count) == 0)
    {
        return true;
    }

    std::fprintf(stderr, "%s: unexpected byte sequence\n", message);
    return false;
}

bool ExpectTrue(bool condition, const char* message) noexcept
{
    if(condition)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected true\n", message);
    return false;
}

std::uint32_t Dword(ConfigSpaceBus& bus, ConfigAddress target,
                    std::uint32_t offset)
{
    return bus.Read(target, offset, 4u);
}

std::uint32_t Byte(ConfigSpaceBus& bus, ConfigAddress target,
                   std::uint32_t offset)
{
    return bus.Read(target, offset, 1u);
}

bool ExpectBootState(ConfigSpaceBus& bus)
{
    // 0:0.0 and 0:0.3
    if(!ExpectEqual(Dword(bus, kHostBridge, 0x00u), 0x02A510DEu,
                    "host bridge vendor and device") ||
       !ExpectEqual(Dword(bus, kHostBridge, 0x08u), 0x060000A1u,
                    "host bridge class and revision") ||
       !ExpectEqual(Byte(bus, kHostBridge, 0x0Eu), 0x80u,
                    "host bridge multi-function header type") ||
       !ExpectEqual(Dword(bus, kHostBridge, 0x84u), 0x03FFFFFFu,
                    "host bridge top of RAM") ||
       !ExpectEqual(Dword(bus, kHostBridge, 0x50u), 0x00000000u,
                    "host bridge unnamed register") ||
       !ExpectEqual(Dword(bus, kHostBridge3, 0x00u), 0x000010DEu,
                    "host bridge function 3 vendor") ||
       !ExpectEqual(Dword(bus, kHostBridge3, 0x40u), 0xF0F0C0C0u,
                    "host bridge function 3 register 40h") ||
       !ExpectEqual(Dword(bus, kHostBridge3, 0x44u), 0x00000000u,
                    "host bridge function 3 register 44h") ||
       !ExpectEqual(Dword(bus, kHostBridge3, 0x5Cu), 0x00000000u,
                    "host bridge function 3 register 5Ch") ||
       !ExpectEqual(Dword(bus, kHostBridge3, 0x6Cu), 0x01230801u,
                    "host bridge function 3 register 6Ch"))
    {
        return false;
    }

    // 0:1.0 and 0:1.1
    if(!ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x00u), 0x01B210DEu,
                    "MCPX ISA bridge vendor and device") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x08u), 0x060100D1u,
                    "MCPX ISA bridge class and revision") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x04u), 0x00000003u,
                    "MCPX ISA bridge command") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x4Cu), 0x0000FDDEu,
                    "MCPX ISA bridge register 4Ch") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x60u), 0x00000400u,
                    "MCPX ISA bridge register 60h") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x68u), 0x00031000u,
                    "MCPX ISA bridge PIRQ steering") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x6Cu), 0x0E065491u,
                    "MCPX ISA bridge interrupt steering") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x84u), 0x00008001u,
                    "MCPX ISA bridge ACPI I/O base") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x9Cu), 0x871CC707u,
                    "MCPX ISA bridge register 9Ch") ||
       !ExpectEqual(Dword(bus, kMcpxIsaBridge, 0xB4u), 0x00000F00u,
                    "MCPX ISA bridge register B4h") ||
       !ExpectEqual(Dword(bus, kMcpxSmbus, 0x00u), 0x01B410DEu,
                    "SMBus vendor and device") ||
       !ExpectEqual(Dword(bus, kMcpxSmbus, 0x08u), 0x0C0500B1u,
                    "SMBus class and revision") ||
       !ExpectEqual(Dword(bus, kMcpxSmbus, 0x04u), 0x00000001u,
                    "SMBus command") ||
       !ExpectEqual(Dword(bus, kMcpxSmbus, 0x14u), 0x0000C001u,
                    "SMBus BAR0") ||
       !ExpectEqual(Dword(bus, kMcpxSmbus, 0x18u), 0x0000C201u,
                    "SMBus BAR1"))
    {
        return false;
    }

    // 0:2.0, 0:3.0, 0:4.0, 0:5.0 and 0:6.0
    if(!ExpectEqual(Dword(bus, kOhciUsb0, 0x00u), 0x01C210DEu,
                    "USB0 vendor and device") ||
       !ExpectEqual(Dword(bus, kOhciUsb0, 0x08u), 0x0C0310B1u,
                    "USB0 class and revision") ||
       !ExpectEqual(Dword(bus, kOhciUsb0, 0x04u), 0x00000007u,
                    "USB0 command") ||
       !ExpectEqual(Dword(bus, kOhciUsb0, 0x10u), 0xFED00000u, "USB0 BAR0") ||
       !ExpectEqual(Byte(bus, kOhciUsb0, 0x3Cu), 0x01u, "USB0 interrupt line") ||
       !ExpectEqual(Byte(bus, kOhciUsb0, 0x3Du), 0x01u, "USB0 interrupt pin") ||
       !ExpectEqual(Dword(bus, kOhciUsb0, 0x50u), 0x0000000Fu,
                    "USB0 register 50h") ||
       !ExpectEqual(Dword(bus, kOhciUsb1, 0x10u), 0xFED08000u, "USB1 BAR0") ||
       !ExpectEqual(Byte(bus, kOhciUsb1, 0x3Cu), 0x09u, "USB1 interrupt line") ||
       !ExpectEqual(Dword(bus, kOhciUsb1, 0x50u), 0x00000030u,
                    "USB1 register 50h") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x00u), 0x01C310DEu,
                    "Ethernet vendor and device") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x08u), 0x020000B1u,
                    "Ethernet class and revision") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x04u), 0x00000007u,
                    "Ethernet command") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x10u), 0xFEF00000u,
                    "Ethernet BAR0") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x14u), 0x0000E001u,
                    "Ethernet BAR1") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x3Cu), 0x04u,
                    "Ethernet interrupt line") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x3Du), 0x01u,
                    "Ethernet interrupt pin") ||
       !ExpectEqual(Dword(bus, kApu, 0x10u), 0xFE800000u, "APU BAR0") ||
       !ExpectEqual(Byte(bus, kApu, 0x3Cu), 0x05u, "APU interrupt line") ||
       !ExpectEqual(Dword(bus, kAci, 0x10u), 0x0000D001u, "ACI BAR0") ||
       !ExpectEqual(Dword(bus, kAci, 0x14u), 0x0000D201u, "ACI BAR1") ||
       !ExpectEqual(Dword(bus, kAci, 0x18u), 0xFEC00000u, "ACI BAR2") ||
       !ExpectEqual(Byte(bus, kAci, 0x3Cu), 0x06u, "ACI interrupt line") ||
       !ExpectEqual(Byte(bus, kAci, 0x3Du), 0x01u, "ACI interrupt pin"))
    {
        return false;
    }

    // 0:9.0, 0:30.0 and 1:0.0
    return ExpectEqual(Dword(bus, kIde, 0x00u), 0x01BC10DEu,
                       "IDE vendor and device") &&
           ExpectEqual(Byte(bus, kIde, 0x3Cu), 0x0Eu, "IDE interrupt line") &&
           ExpectEqual(Dword(bus, kIde, 0x58u), 0x20202020u, "IDE register 58h") &&
           ExpectEqual(Dword(bus, kIde, 0x60u), 0x00000000u, "IDE register 60h") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x00u), 0x01B710DEu,
                       "AGP bridge vendor and device") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x08u), 0x060400A1u,
                       "AGP bridge class and revision") &&
           ExpectEqual(Byte(bus, kAgpBridge, 0x0Eu), 0x01u, "AGP bridge header type") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x04u), 0x00000007u,
                       "AGP bridge command") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x18u), 0x00010100u,
                       "AGP bridge bus numbers") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x20u), 0xFDF0FD00u,
                       "AGP bridge memory window") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x24u), 0xF7F0F000u,
                       "AGP bridge prefetchable window") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x4Cu), 0x00000001u,
                       "AGP bridge register 4Ch") &&
           ExpectEqual(Dword(bus, kNv2a, 0x00u), 0x02A010DEu,
                       "NV2A vendor and device") &&
           ExpectEqual(Dword(bus, kNv2a, 0x08u), 0x030000A1u,
                       "NV2A class and revision") &&
           ExpectEqual(Dword(bus, kNv2a, 0x04u), 0x00000007u, "NV2A command") &&
           ExpectEqual(Dword(bus, kNv2a, 0x10u), 0xFD000000u, "NV2A BAR0") &&
           ExpectEqual(Dword(bus, kNv2a, 0x14u), 0xF0000000u, "NV2A BAR1") &&
           ExpectEqual(Byte(bus, kNv2a, 0x3Cu), 0x03u, "NV2A interrupt line") &&
           ExpectEqual(Byte(bus, kNv2a, 0x3Du), 0x01u, "NV2A interrupt pin");
}

bool TestByteLanes(ConfigSpaceBus& bus)
{
    // What the kernel's byte and word cycles see at CFCh plus the low bits
    // of the register number: least significant byte at the lowest address.
    return ExpectEqual(bus.Read(kNv2a, 0x10u, 1u), 0x00u, "NV2A BAR0 byte 0") &&
           ExpectEqual(bus.Read(kNv2a, 0x13u, 1u), 0xFDu, "NV2A BAR0 byte 3") &&
           ExpectEqual(bus.Read(kNv2a, 0x10u, 2u), 0x0000u, "NV2A BAR0 word 0") &&
           ExpectEqual(bus.Read(kNv2a, 0x12u, 2u), 0xFD00u, "NV2A BAR0 word 2") &&
           ExpectEqual(bus.Read(kMcpxSmbus, 0x14u, 2u), 0xC001u, "SMBus BAR0 word") &&
           ExpectEqual(bus.Read(kMcpxSmbus, 0x15u, 1u), 0xC0u, "SMBus BAR0 byte 1") &&
           ExpectEqual(bus.Read(kMcpxIsaBridge, 0x6Du, 1u), 0x54u,
                       "interrupt steering byte 1") &&
           ExpectEqual(bus.Read(kAgpBridge, 0x19u, 2u), 0x0101u,
                       "AGP bridge secondary and subordinate bus");
}

bool TestWrap(ConfigSpaceBus& bus)
{
    // An access that runs past FFh continues at 00h, and address fields wrap
    // in their own width.
    return ExpectEqual(bus.Read(kNv2a, 0xFFu, 4u), 0xA010DE00u,
                       "dword from FFh wraps to the vendor") &&
           ExpectEqual(bus.Read(kHostBridge, 0x100u, 4u), 0x02A510DEu,
                       "offset 100h is offset 00h") &&
           ExpectEqual(bus.Read(ConfigAddress{ 0x100u, 32u, 8u }, 0x00u, 4u),
                       0x02A510DEu, "bus, device and function wrap");
}

bool TestAbsentFunctions(ConfigSpaceBus& bus)
{
    constexpr ConfigAddress Absent[]{
        { 0u, 0u, 1u },
        { 0u, 0u, 2u },
        { 0u, 0u, 4u },
        { 0u, 7u, 0u },
        { 0u, 10u, 0u },
        { 0u, 29u, 0u },
        { 0u, 31u, 7u },
        { 1u, 0u, 1u },
        { 1u, 1u, 0u },
        { 2u, 0u, 0u },
        { 0xFFu, 0x1Fu, 7u },
    };
    for(const ConfigAddress& target : Absent)
    {
        if(!ExpectEqual(bus.Read(target, 0x00u, 1u), 0xFFu,
                        "absent function byte") ||
           !ExpectEqual(bus.Read(target, 0x3Fu, 2u), 0xFFFFu,
                        "absent function word") ||
           !ExpectEqual(bus.Read(target, 0xFCu, 4u), 0xFFFFFFFFu,
                        "absent function dword"))
        {
            return false;
        }
    }

    // Writes to an absent function reach nothing, least of all a neighbour.
    bus.Write(ConfigAddress{ 0u, 1u, 2u }, 0x00u, 4u, 0x12345678u);
    bus.Write(ConfigAddress{ 0u, 0u, 1u }, 0x40u, 4u, 0xFFFFFFFFu);
    bus.Write(ConfigAddress{ 1u, 0u, 3u }, 0x10u, 4u, 0u);
    return ExpectEqual(Dword(bus, kMcpxSmbus, 0x14u), 0x0000C001u,
                       "SMBus BAR0 after a write to 0:1.2") &&
           ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x04u), 0x00000003u,
                       "ISA bridge command after a write to 0:1.2") &&
           ExpectEqual(Dword(bus, kHostBridge3, 0x40u), 0xF0F0C0C0u,
                       "function 3 register after a write to 0:0.1") &&
           ExpectEqual(Dword(bus, kNv2a, 0x10u), 0xFD000000u,
                       "NV2A BAR0 after a write to 1:0.3");
}

bool TestReadOnlyFields(ConfigSpaceBus& bus)
{
    // PCI makes identification, status, class code, header type, BIST and
    // the interrupt pin hard-wired.
    bus.Write(kEthernet, 0x00u, 4u, 0xFFFFFFFFu);
    bus.Write(kEthernet, 0x08u, 4u, 0x00000000u);
    bus.Write(kEthernet, 0x03u, 1u, 0x7Fu);
    bus.Write(kEthernet, 0x06u, 1u, 0xFFu);
    bus.Write(kEthernet, 0x0Eu, 1u, 0x81u);
    bus.Write(kEthernet, 0x0Fu, 4u, 0xFFFFFFFFu);
    bus.Write(kEthernet, 0x3Du, 4u, 0x00000000u);
    if(!ExpectEqual(Dword(bus, kEthernet, 0x00u), 0x01C310DEu,
                    "Ethernet identification is read-only") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x08u), 0x020000B1u,
                    "Ethernet class and revision are read-only") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x06u), 0x00u,
                    "Ethernet status is read-only") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x0Eu), 0x00u,
                    "Ethernet header type is read-only") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x3Du), 0x01u,
                    "Ethernet interrupt pin is read-only"))
    {
        return false;
    }

    // Everything else in the header takes the write. A dword over the command
    // register changes the command and leaves the status alone.
    bus.Write(kEthernet, 0x0Cu, 1u, 0x08u);
    bus.Write(kEthernet, 0x3Cu, 1u, 0x0Au);
    bus.Write(kEthernet, 0x04u, 4u, 0xFFFFFFFFu);
    if(!ExpectEqual(Byte(bus, kEthernet, 0x0Cu), 0x08u,
                    "cache line size takes a write") ||
       !ExpectEqual(Byte(bus, kEthernet, 0x3Cu), 0x0Au,
                    "interrupt line takes a write") ||
       !ExpectEqual(Dword(bus, kEthernet, 0x04u), 0x0000FFFFu,
                    "dword at 04h writes the command only"))
    {
        return false;
    }

    // A bridge keeps its secondary status; the boot ROM disable bit of the
    // ISA bridge is an ordinary writable bit.
    bus.Write(kAgpBridge, 0x1Eu, 2u, 0xFFFFu);
    bus.Write(kAgpBridge, 0x18u, 1u, 0x02u);
    bus.Write(kMcpxIsaBridge, 0x80u, 1u, 0x02u);
    return ExpectEqual(bus.Read(kAgpBridge, 0x1Eu, 2u), 0x0000u,
                       "AGP bridge secondary status is read-only") &&
           ExpectEqual(Byte(bus, kAgpBridge, 0x18u), 0x02u,
                       "AGP bridge primary bus takes a write") &&
           ExpectEqual(Byte(bus, kMcpxIsaBridge, 0x80u), 0x02u,
                       "ISA bridge boot ROM disable takes a write");
}

bool TestReset(ConfigSpaceBus& bus)
{
    bus.Write(kNv2a, 0x10u, 4u, 0u);
    bus.Reset();
    ConfigSpaceBus fresh{};
    return ExpectEqual(Dword(bus, kEthernet, 0x00u), 0x01C310DEu,
                       "identification is back after a reset") &&
           ExpectEqual(Dword(bus, kEthernet, 0x04u), 0x00000007u,
                       "command is back after a reset") &&
           ExpectEqual(Byte(bus, kEthernet, 0x3Cu), 0x04u,
                       "interrupt line is back after a reset") &&
           ExpectEqual(Byte(bus, kEthernet, 0x0Cu), 0x00u,
                       "cache line size is back after a reset") &&
           ExpectEqual(Byte(bus, kAgpBridge, 0x18u), 0x00u,
                       "bus number is back after a reset") &&
           ExpectEqual(Byte(bus, kMcpxIsaBridge, 0x80u), 0x00u,
                       "boot ROM disable is clear after a reset") &&
           ExpectEqual(Dword(bus, kNv2a, 0x10u), 0xFD000000u,
                       "NV2A BAR0 is back after a reset") &&
           ExpectTrue(ExpectBootState(bus), "reset restores the boot state") &&
           ExpectEqual(Dword(bus, kHostBridge3, 0x6Cu),
                       Dword(fresh, kHostBridge3, 0x6Cu),
                       "a reset bus matches a fresh bus");
}

bool TestWidths()
{
    // The retail kernel's table: rows are the register number and 3, columns
    // the remaining length and 3.
    constexpr std::uint32_t Expected[4][4] = {
        { 4u, 1u, 2u, 2u },
        { 1u, 1u, 1u, 1u },
        { 2u, 1u, 2u, 2u },
        { 1u, 1u, 1u, 1u },
    };
    for(std::uint32_t low = 0; low < 4u; ++low)
    {
        for(std::uint32_t remaining = 0; remaining < 4u; ++remaining)
        {
            if(!ExpectEqual(NextPciConfigAccessWidth(low, remaining),
                            Expected[low][remaining],
                            "access width of the retail table"))
            {
                return false;
            }
        }
    }

    // Only the low two bits matter, and a width never exceeds what is left.
    for(std::uint32_t length = 1u; length <= 3u; ++length)
    {
        for(std::uint32_t register_number = 0u; register_number < 8u;
            ++register_number)
        {
            if(NextPciConfigAccessWidth(register_number, length) > length)
            {
                std::fprintf(stderr, "width %u exceeds the remaining %u\n",
                             NextPciConfigAccessWidth(register_number, length),
                             length);
                return false;
            }
        }
    }
    return ExpectEqual(NextPciConfigAccessWidth(0xF4u, 0x104u), 4u,
                       "width uses the low two bits only") &&
           ExpectEqual(NextPciConfigAccessWidth(0xFFu, 0x107u), 1u,
                       "width of an odd register and odd length");
}

bool ExpectAddress(const ConfigAddress& actual, std::uint32_t bus,
                   std::uint32_t device, std::uint32_t function,
                   const char* message) noexcept
{
    if(actual.bus == bus && actual.device == device &&
       actual.function == function)
    {
        return true;
    }

    std::fprintf(stderr, "%s: got %u:%u.%u\n", message, actual.bus,
                 actual.device, actual.function);
    return false;
}

bool TestSlotDecode()
{
    return ExpectAddress(DecodePciConfigAddress(0u, 0u), 0u, 0u, 0u, "slot 0") &&
           ExpectAddress(DecodePciConfigAddress(0u, 0x1Eu), 0u, 30u, 0u,
                         "AGP bridge slot") &&
           ExpectAddress(DecodePciConfigAddress(0u, 0xE5u), 0u, 5u, 7u,
                         "slot 0xE5") &&
           ExpectAddress(DecodePciConfigAddress(1u, 0u), 1u, 0u, 0u, "bus 1") &&
           ExpectAddress(DecodePciConfigAddress(0x1FFu, 0x1E2u), 0xFFu, 2u, 7u,
                         "bus and slot wrap") &&
           ExpectAddress(DecodePciConfigAddress(0x100u, 0x100u), 0u, 0u, 0u,
                         "bus 100h is bus 0");
}

bool TestTransfer(ConfigSpaceBus& bus)
{
    // A 256-byte read of the NV2A: every register no evidence names is zero.
    std::array<std::uint8_t, 256> image{};
    TransferPciConfigSpace(bus, 1u, 0u, 0u, image.data(), 256u, false);
    std::array<std::uint8_t, 256> expected{};
    const std::pair<std::uint32_t, std::uint32_t> dwords[]{
        { 0x00u, 0x02A010DEu },
        { 0x04u, 0x00000007u },
        { 0x08u, 0x030000A1u },
        { 0x10u, 0xFD000000u },
        { 0x14u, 0xF0000000u },
        { 0x3Cu, 0x00000103u },
    };
    for(const auto& [offset, value] : dwords)
    {
        for(std::uint32_t byte = 0; byte < 4u; ++byte)
        {
            expected[offset + byte] =
                static_cast<std::uint8_t>(value >> (8u * byte));
        }
    }
    if(!ExpectBytes(image.data(), expected.data(), image.size(),
                    "NV2A configuration space image"))
    {
        return false;
    }

    // Register numbers past FFh continue at 00h: a word from FEh, then a word
    // from 00h.
    std::array<std::uint8_t, 4> wrapped{};
    TransferPciConfigSpace(bus, 1u, 0u, 0xFEu, wrapped.data(), 4u, false);
    const std::uint8_t expectedWrap[]{ 0x00u, 0x00u, 0xDEu, 0x10u };
    if(!ExpectBytes(wrapped.data(), expectedWrap, wrapped.size(),
                    "transfer from FEh wraps"))
    {
        return false;
    }

    // Five bytes are not a dword and a byte: the kernel's table makes them a
    // byte, a byte, a word and a byte. They land in order, and the rest of
    // the last register keeps its value.
    std::uint8_t oddBytes[]{ 0x11u, 0x22u, 0x33u, 0x44u, 0x55u };
    TransferPciConfigSpace(bus, 0u, 0x60u, 0x40u, oddBytes, 5u, true);
    // Six bytes from an odd register go as four bytes and a word.
    std::uint8_t sixBytes[]{ 0x01u, 0x02u, 0x03u, 0x04u, 0x05u, 0x06u };
    TransferPciConfigSpace(bus, 0u, 0x1Eu, 0x71u, sixBytes, 6u, true);
    // A transfer of no bytes touches nothing.
    std::array<std::uint8_t, 4> untouched{ 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    TransferPciConfigSpace(bus, 1u, 0u, 0x10u, untouched.data(), 0u, false);
    // Reading an absent function yields all ones, and writing one changes
    // nothing.
    std::array<std::uint8_t, 4> absent{};
    TransferPciConfigSpace(bus, 0u, 0x40u, 0u, absent.data(), 4u, false);
    std::uint8_t zeros[]{ 0x00u, 0x00u, 0x00u, 0x00u };
    TransferPciConfigSpace(bus, 0u, 0x41u, 0x10u, zeros, 4u, true);

    const std::uint8_t ones[]{ 0xFFu, 0xFFu, 0xFFu, 0xFFu };
    const std::uint8_t untouchedBytes[]{ 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    return ExpectEqual(Dword(bus, kHostBridge3, 0x40u), 0x44332211u,
                       "odd-length write, first register") &&
           ExpectEqual(Byte(bus, kHostBridge3, 0x44u), 0x55u,
                       "odd-length write, last byte") &&
           ExpectEqual(Dword(bus, kAgpBridge, 0x70u), 0x03020100u,
                       "six-byte write, first register") &&
           ExpectEqual(bus.Read(kAgpBridge, 0x74u, 2u), 0x0504u,
                       "six-byte write, last word") &&
           ExpectEqual(Byte(bus, kAgpBridge, 0x77u), 0x00u,
                       "six-byte write leaves the next byte") &&
           ExpectBytes(untouched.data(), untouchedBytes, untouched.size(),
                       "zero-length transfer") &&
           ExpectBytes(absent.data(), ones, absent.size(),
                       "transfer from an absent function") &&
           ExpectEqual(Dword(bus, kMcpxIsaBridge, 0x04u), 0x00000003u,
                       "transfer to 0:1.2 spares 0:1.0") &&
           ExpectEqual(Dword(bus, kMcpxSmbus, 0x10u), 0x00000000u,
                       "transfer to 0:1.2 spares 0:1.1");
}

bool TestBootBus()
{
    ConfigSpaceBus& bootBus = cxbx::pci::BootBus();
    if(!ExpectTrue(&bootBus == &cxbx::pci::BootBus(),
                   "BootBus is one bus") ||
       !ExpectEqual(Dword(bootBus, kNv2a, 0x10u), 0xFD000000u,
                    "boot bus starts in boot state"))
    {
        return false;
    }

    bootBus.Write(kNv2a, 0x10u, 4u, 0u);
    if(!ExpectEqual(Dword(bootBus, kNv2a, 0x10u), 0x00000000u,
                    "boot bus takes a write"))
    {
        return false;
    }

    bootBus.Reset();
    return ExpectTrue(ExpectBootState(bootBus), "boot bus resets");
}

} // namespace

int main() noexcept
{
    ConfigSpaceBus bus{};

    if(!ExpectBootState(bus) || !TestByteLanes(bus) || !TestWrap(bus))
    {
        return 1;
    }

    // The wrap test reads past FFh with a dword, and writes nothing; the
    // write tests each start from the boot state.
    bus.Reset();
    if(!TestAbsentFunctions(bus))
    {
        return 1;
    }

    bus.Reset();
    if(!TestReadOnlyFields(bus))
    {
        return 1;
    }

    if(!TestReset(bus) || !TestWidths() || !TestSlotDecode())
    {
        return 1;
    }

    bus.Reset();
    if(!TestTransfer(bus) || !TestBootBus())
    {
        return 1;
    }

    return 0;
}
