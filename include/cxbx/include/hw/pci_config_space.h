// Boot-time PCI configuration space of the Xbox chipset: the functions the
// console answers for, each holding the registers the retail kernel leaves
// behind when a title starts.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace cxbx::pci
{

// Bytes of configuration space per function.
inline constexpr std::uint32_t ConfigSpaceSize = 0x100u;

// The functions the chipset answers for, in bus, device, function order.
enum class ConfigFunction : std::size_t
{
    HostBridge = 0,
    HostBridgeFunction3,
    McpxIsaBridge,
    McpxSmbus,
    OhciUsb0,
    OhciUsb1,
    Ethernet,
    AudioProcessingUnit,
    AudioCodecInterface,
    IdeController,
    AgpBridge,
    Nv2a,
};

inline constexpr std::size_t ConfigFunctionCount = 12;

// One function of the bus, as CONFIG_ADDRESS bits 23:8 name it.
struct ConfigAddress
{
    std::uint32_t bus = 0;
    std::uint32_t device = 0;
    std::uint32_t function = 0;
};

// Configuration space of every present function. Each configuration cycle is
// atomic; a sequence of cycles is not.
class ConfigSpaceBus final
{
  public:
    // Starts in boot state.
    ConfigSpaceBus() noexcept;

    // Restores every function to its boot-time contents.
    void Reset() noexcept;

    // One configuration cycle, as the CPU issues it through ports CF8h and
    // CFCh. `offset` is the register byte and `size` the byte count, at most
    // four; bytes are least significant first and the space wraps after FFh.
    // Bus, device and function are taken modulo 256, 32 and 8. A function
    // that is not present reads as all ones and ignores writes.
    [[nodiscard]] std::uint32_t Read(ConfigAddress address,
                                     std::uint32_t offset, std::uint32_t size);
    void Write(ConfigAddress address, std::uint32_t offset,
               std::uint32_t size, std::uint32_t value);

  private:
    std::mutex mutex_;
    std::array<std::uint8_t, ConfigFunctionCount * ConfigSpaceSize> space_;
};

// The console's bus, as the kernel leaves it when a title starts.
[[nodiscard]] ConfigSpaceBus& BootBus() noexcept;

} // namespace cxbx::pci
