#include "hw/pci_config_space.h"

#include <algorithm>

namespace cxbx::pci
{

namespace
{

constexpr std::uint32_t DwordSize = sizeof(std::uint32_t);
constexpr std::uint32_t BitsPerByte = 8u;
constexpr std::size_t AbsentFunction = static_cast<std::size_t>(-1);
constexpr std::uint32_t HeaderTypeOffset = 0x0Eu;
constexpr std::uint32_t HeaderTypeMask = 0x7Fu;
constexpr std::uint32_t HeaderTypePciToPciBridge = 0x01u;

struct BootRegister
{
    ConfigFunction function;
    std::uint32_t offset;
    std::uint32_t value;
};

// CONFIG_ADDRESS bits 23:8 that select each function: bus, device, function.
constexpr std::uint32_t BootFunctionAddresses[ConfigFunctionCount] = {
    0x000000u, // 0:0.0
    0x000300u, // 0:0.3
    0x000800u, // 0:1.0
    0x000900u, // 0:1.1
    0x001000u, // 0:2.0
    0x001800u, // 0:3.0
    0x002000u, // 0:4.0
    0x002800u, // 0:5.0
    0x003000u, // 0:6.0
    0x004800u, // 0:9.0
    0x00F000u, // 0:30.0
    0x010000u, // 1:0.0
};

// The state each function boots with, one register per line. Every line
// carries the evidence behind its value:
//   R  the retail kernel's boot init table writes it. Final value, the same
//      in kernel builds 3944, 4034, 4817, 5101 and 5838 unless the line says
//      otherwise.
//   K  the kernel 1.1 state, as observed on hardware by the FlashBIOS
//      bring-up notes.
//   X  a constant of the xemu device model: identification, or a routing
//      register it documents as hard-wired.
//   C  chosen here; the line says on what basis.
// A register no line names reads as zero. Registers that only FlashBIOS
// writes, without a kernel observation behind them, are left out.
constexpr BootRegister BootRegisters[]{
    // 0:0.0 host bridge
    { ConfigFunction::HostBridge, 0x00u, 0x02A510DEu }, // X
    { ConfigFunction::HostBridge, 0x08u, 0x060000A1u }, // X
    { ConfigFunction::HostBridge, 0x0Eu, 0x00000080u }, // C multi-function: 0:0.3 answers
    { ConfigFunction::HostBridge, 0x84u, 0x03FFFFFFu }, // R top of the 64 MiB of RAM

    // 0:0.3 host bridge, function 3
    { ConfigFunction::HostBridgeFunction3, 0x00u, 0x000010DEu }, // C the chipset vendor; the device ID and class code are not known
    { ConfigFunction::HostBridgeFunction3, 0x0Eu, 0x00000083u }, // C multi-function, function 3
    { ConfigFunction::HostBridgeFunction3, 0x40u, 0xF0F0C0C0u }, // R
    { ConfigFunction::HostBridgeFunction3, 0x44u, 0x00000000u }, // R kernel 5838; 00C00000h in the other four builds
    { ConfigFunction::HostBridgeFunction3, 0x5Cu, 0x00000000u }, // R kernel 5838; 04070000h in the other four builds
    { ConfigFunction::HostBridgeFunction3, 0x6Cu, 0x01230801u }, // R

    // 0:1.0 MCPX ISA bridge
    { ConfigFunction::McpxIsaBridge, 0x00u, 0x01B210DEu }, // X
    { ConfigFunction::McpxIsaBridge, 0x08u, 0x060100D1u }, // X class code; C revision D1h, the lowest the FlashBIOS notes count as MCPX 1.1 (xemu has B2h, with the 1.0 register layout)
    { ConfigFunction::McpxIsaBridge, 0x0Eu, 0x00000080u }, // C multi-function: 0:1.1 answers
    { ConfigFunction::McpxIsaBridge, 0x04u, 0x00000003u }, // R command
    { ConfigFunction::McpxIsaBridge, 0x4Cu, 0x0000FDDEu }, // R
    { ConfigFunction::McpxIsaBridge, 0x60u, 0x00000400u }, // R the table only sets bit 10; the other bits are not known and read as zero
    { ConfigFunction::McpxIsaBridge, 0x68u, 0x00031000u }, // X PIRQ steering: PIRQC is IRQ 3
    { ConfigFunction::McpxIsaBridge, 0x6Cu, 0x0E065491u }, // X interrupt steering, a nibble per device
    { ConfigFunction::McpxIsaBridge, 0x84u, 0x00008001u }, // R ACPI I/O base 8000h, enabled; the 1.0 kernels program it at 10h
    { ConfigFunction::McpxIsaBridge, 0x9Cu, 0x871CC707u }, // R
    { ConfigFunction::McpxIsaBridge, 0xB4u, 0x00000F00u }, // R the table only sets bits 11:8; the other bits are not known and read as zero

    // 0:1.1 MCPX SMBus
    { ConfigFunction::McpxSmbus, 0x00u, 0x01B410DEu }, // X
    { ConfigFunction::McpxSmbus, 0x08u, 0x0C0500B1u }, // X
    { ConfigFunction::McpxSmbus, 0x0Eu, 0x00000081u }, // C multi-function, function 1
    { ConfigFunction::McpxSmbus, 0x04u, 0x00000001u }, // R command
    { ConfigFunction::McpxSmbus, 0x14u, 0x0000C001u }, // R BAR0: I/O ports from C000h
    { ConfigFunction::McpxSmbus, 0x18u, 0x0000C201u }, // R BAR1: I/O ports from C200h

    // 0:2.0 and 0:3.0 OHCI USB controllers
    { ConfigFunction::OhciUsb0, 0x00u, 0x01C210DEu }, // X
    { ConfigFunction::OhciUsb0, 0x08u, 0x0C0310B1u }, // X
    { ConfigFunction::OhciUsb0, 0x04u, 0x00000007u }, // K command; bits the kernel leaves alone are not known and read as zero
    { ConfigFunction::OhciUsb0, 0x10u, 0xFED00000u }, // K BAR0
    { ConfigFunction::OhciUsb0, 0x3Cu, 0x00000101u }, // K interrupt line 1; X interrupt pin INTA
    { ConfigFunction::OhciUsb0, 0x50u, 0x0000000Fu }, // K
    { ConfigFunction::OhciUsb1, 0x00u, 0x01C210DEu }, // X
    { ConfigFunction::OhciUsb1, 0x08u, 0x0C0310B1u }, // X
    { ConfigFunction::OhciUsb1, 0x04u, 0x00000007u }, // K command; as 0:2.0
    { ConfigFunction::OhciUsb1, 0x10u, 0xFED08000u }, // K BAR0
    { ConfigFunction::OhciUsb1, 0x3Cu, 0x00000109u }, // K interrupt line 9; X interrupt pin INTA
    { ConfigFunction::OhciUsb1, 0x50u, 0x00000030u }, // K

    // 0:4.0 Ethernet
    { ConfigFunction::Ethernet, 0x00u, 0x01C310DEu }, // X
    { ConfigFunction::Ethernet, 0x08u, 0x020000B1u }, // X
    { ConfigFunction::Ethernet, 0x04u, 0x00000007u }, // K command; as 0:2.0
    { ConfigFunction::Ethernet, 0x10u, 0xFEF00000u }, // K BAR0
    { ConfigFunction::Ethernet, 0x14u, 0x0000E001u }, // K BAR1: I/O ports from E000h
    { ConfigFunction::Ethernet, 0x3Cu, 0x00000104u }, // K interrupt line 4; X interrupt pin INTA

    // 0:5.0 audio processing unit
    { ConfigFunction::AudioProcessingUnit, 0x00u, 0x01B010DEu }, // X
    { ConfigFunction::AudioProcessingUnit, 0x08u, 0x040100B1u }, // X
    { ConfigFunction::AudioProcessingUnit, 0x04u, 0x00000007u }, // K command; as 0:2.0
    { ConfigFunction::AudioProcessingUnit, 0x10u, 0xFE800000u }, // K BAR0
    { ConfigFunction::AudioProcessingUnit, 0x3Cu, 0x00000105u }, // K interrupt line 5; X interrupt pin INTA

    // 0:6.0 audio codec interface
    { ConfigFunction::AudioCodecInterface, 0x00u, 0x01B110DEu }, // X
    { ConfigFunction::AudioCodecInterface, 0x08u, 0x040100B1u }, // X
    { ConfigFunction::AudioCodecInterface, 0x04u, 0x00000007u }, // K command; as 0:2.0
    { ConfigFunction::AudioCodecInterface, 0x10u, 0x0000D001u }, // K BAR0 low word: I/O ports from D000h; the high word is not known and reads as zero
    { ConfigFunction::AudioCodecInterface, 0x14u, 0x0000D201u }, // K BAR1 low word: I/O ports from D200h; the high word as BAR0
    { ConfigFunction::AudioCodecInterface, 0x18u, 0xFEC00000u }, // K BAR2
    { ConfigFunction::AudioCodecInterface, 0x3Cu, 0x00000106u }, // X interrupt line 6; interrupt pin INTA

    // 0:9.0 IDE controller. Only its identity and these registers are known.
    { ConfigFunction::IdeController, 0x00u, 0x01BC10DEu }, // X; class code and revision are not modelled
    { ConfigFunction::IdeController, 0x3Cu, 0x0000000Eu }, // X interrupt line 14
    { ConfigFunction::IdeController, 0x58u, 0x20202020u }, // K
    { ConfigFunction::IdeController, 0x60u, 0x00000000u }, // K

    // 0:30.0 AGP bridge to bus 1
    { ConfigFunction::AgpBridge, 0x00u, 0x01B710DEu }, // X
    { ConfigFunction::AgpBridge, 0x08u, 0x060400A1u }, // X
    { ConfigFunction::AgpBridge, 0x0Eu, 0x00000001u }, // X header type 1
    { ConfigFunction::AgpBridge, 0x04u, 0x00000007u }, // R command
    { ConfigFunction::AgpBridge, 0x18u, 0x00010100u }, // R bus numbers: primary 0, secondary 1, subordinate 1
    { ConfigFunction::AgpBridge, 0x20u, 0xFDF0FD00u }, // R memory window FD000000h to FDFFFFFFh
    { ConfigFunction::AgpBridge, 0x24u, 0xF7F0F000u }, // R prefetchable window F0000000h to F7FFFFFFh
    { ConfigFunction::AgpBridge, 0x4Cu, 0x00000001u }, // R

    // 1:0.0 NV2A
    { ConfigFunction::Nv2a, 0x00u, 0x02A010DEu }, // X
    { ConfigFunction::Nv2a, 0x08u, 0x030000A1u }, // X
    { ConfigFunction::Nv2a, 0x04u, 0x00000007u }, // R command
    { ConfigFunction::Nv2a, 0x10u, 0xFD000000u }, // R BAR0: the register aperture
    { ConfigFunction::Nv2a, 0x14u, 0xF0000000u }, // R BAR1
    { ConfigFunction::Nv2a, 0x3Cu, 0x00000103u }, // X interrupt line 3; interrupt pin INTA
};

constexpr std::size_t BootImageSize =
    ConfigFunctionCount * ConfigSpaceSize;

// The boot state as one image of every function's space. Building it at
// compile time also rejects a register that would run past FFh.
constexpr std::array<std::uint8_t, BootImageSize> MakeBootImage()
{
    std::array<std::uint8_t, BootImageSize> image{};
    for(const BootRegister& reg : BootRegisters)
    {
        const std::size_t base =
            static_cast<std::size_t>(reg.function) * ConfigSpaceSize;
        for(std::uint32_t byte = 0; byte < DwordSize; ++byte)
        {
            image[base + reg.offset + byte] =
                static_cast<std::uint8_t>(reg.value >> (BitsPerByte * byte));
        }
    }
    return image;
}

constexpr std::array<std::uint8_t, BootImageSize> BootImage = MakeBootImage();

constexpr std::size_t BootFunctionIndex(ConfigAddress target)
{
    const std::uint32_t address = ((target.bus & 0xFFu) << 16u) |
                                  ((target.device & 0x1Fu) << 11u) |
                                  ((target.function & 0x07u) << 8u);
    for(std::size_t index = 0; index < ConfigFunctionCount; ++index)
    {
        if(BootFunctionAddresses[index] == address)
        {
            return index;
        }
    }
    return AbsentFunction;
}

// Bits of one configuration byte that software can change. The rest is what
// PCI makes hard-wired: identification, status, class code, header type,
// BIST, and the interrupt pin and latency fields that end the header. A
// bridge keeps its secondary status the same way.
constexpr std::uint8_t WritableMask(bool bridge, std::uint32_t offset)
{
    const bool readOnly =
        offset < 0x04u || (offset >= 0x06u && offset < 0x0Cu) ||
        offset == 0x0Eu || offset == 0x0Fu ||
        (offset >= 0x3Du && offset < 0x40u) ||
        (bridge && offset >= 0x1Eu && offset < 0x20u);
    return readOnly ? std::uint8_t{ 0x00u } : std::uint8_t{ 0xFFu };
}

} // namespace

ConfigSpaceBus::ConfigSpaceBus() noexcept : space_(BootImage)
{
}

void ConfigSpaceBus::Reset() noexcept
{
    const std::lock_guard<std::mutex> lock(mutex_);
    space_ = BootImage;
}

std::uint32_t ConfigSpaceBus::Read(ConfigAddress address,
                                   std::uint32_t offset, std::uint32_t size)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t index = BootFunctionIndex(address);
    const std::uint32_t count = std::min(size, DwordSize);
    std::uint32_t value = 0;
    for(std::uint32_t byte = 0; byte < count; ++byte)
    {
        const std::uint32_t at = (offset + byte) & (ConfigSpaceSize - 1u);
        const std::uint32_t data =
            index == AbsentFunction
                ? 0xFFu
                : std::uint32_t{ space_[index * ConfigSpaceSize + at] };
        value |= data << (BitsPerByte * byte);
    }
    return value;
}

void ConfigSpaceBus::Write(ConfigAddress address, std::uint32_t offset,
                           std::uint32_t size, std::uint32_t value)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t index = BootFunctionIndex(address);
    if(index == AbsentFunction)
    {
        return;
    }

    const std::size_t base = index * ConfigSpaceSize;
    const bool bridge =
        (space_[base + HeaderTypeOffset] & HeaderTypeMask) ==
        HeaderTypePciToPciBridge;
    const std::uint32_t count = std::min(size, DwordSize);
    for(std::uint32_t byte = 0; byte < count; ++byte)
    {
        const std::uint32_t at = (offset + byte) & (ConfigSpaceSize - 1u);
        const std::uint32_t mask = WritableMask(bridge, at);
        std::uint8_t& slot = space_[base + at];
        slot = static_cast<std::uint8_t>(
            (slot & ~mask) | ((value >> (BitsPerByte * byte)) & mask));
    }
}

ConfigSpaceBus& BootBus() noexcept
{
    static ConfigSpaceBus bus;
    return bus;
}

} // namespace cxbx::pci
