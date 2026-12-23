#pragma once

#include "hw/console_settings.h"

#include <cstdint>
#include <mutex>
#include <optional>

namespace cxbx::hw
{

// Synchronous SMBus transactions at the kernel HAL boundary. The low bit
// of the slave address is supplied by the operation, as in the Xbox HAL.
class ConsoleSmbus final
{
  public:
    static constexpr std::uint8_t Smc = 0x20;
    static constexpr std::uint8_t TrayState = 0x10;
    static constexpr std::uint8_t StandardAvPack = 6;

    explicit ConsoleSmbus(settings::ConsoleSettings& store) : store_(store) {}

    [[nodiscard]] std::optional<std::uint16_t> Read(std::uint8_t address,
                                                    std::uint8_t command, bool word);
    [[nodiscard]] bool Write(std::uint8_t address, std::uint8_t command,
                             bool word, std::uint16_t value);
    void EnableSecureTrayEject();
    [[nodiscard]] bool ResetOnEject() const;

  private:
    settings::ConsoleSettings& store_;
    mutable std::mutex mutex_;
    std::uint8_t versionIndex_{};
    std::uint8_t errorCode_{};
    std::uint8_t scratch_{};
    bool resetOnEject_{};
};

} // namespace cxbx::hw
