// Non-volatile settings of the console: the 256-byte EEPROM image and the
// record tables the retail kernel uses to answer ExQueryNonVolatileSetting
// and ExSaveNonVolatileSetting.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace cxbx::settings
{

// Bytes in the EEPROM image.
inline constexpr std::uint32_t ImageSize = 0x100u;

// The registry type a record carries.
enum class SettingType : std::uint32_t
{
    Binary = 3,
    Dword = 4,
};

// What a query or a save answers, before the kernel turns it into a status.
enum class SettingStatus : std::uint8_t
{
    Success,
    NameNotFound,
    BufferTooSmall,
    InvalidParameter,
};

// The console's settings as a title sees them. Each call is atomic, as it is
// under the kernel's settings lock. Defaults to memory-only storage.
class ConsoleSettings final
{
  public:
    // Starts as the default console.
    ConsoleSettings() noexcept;

    // Restores the default console.
    void Reset() noexcept;

    // Load and persist dashboard preferences. A missing file starts fresh.
    // A malformed file leaves the current settings intact.
    [[nodiscard]] bool AttachPreferences(const std::string& root);

    // Raw SMBus transfers share the record store. The caller owns checksums
    // when writing individual bytes directly to the EEPROM.
    [[nodiscard]] std::uint16_t ReadEeprom(std::uint8_t offset, bool word) const;
    void WriteEeprom(std::uint8_t offset, bool word, std::uint16_t value);

    // ExQueryNonVolatileSetting. `type` and `result_length` may be null. A
    // null `value` is not written, where the kernel would fault.
    [[nodiscard]] SettingStatus Query(std::uint32_t index,
                                      std::uint32_t* type, std::uint8_t* value,
                                      std::uint32_t value_length,
                                      std::uint32_t* result_length) const;

    // ExSaveNonVolatileSetting. A null `value` writes zeros, where the
    // kernel would fault.
    [[nodiscard]] SettingStatus Save(std::uint32_t index,
                                     const std::uint8_t* value,
                                     std::uint32_t value_length);

  private:
    void SavePreferences() const;
    std::string preferences_;
    void RefreshChecksum(std::uint32_t offset, std::uint32_t size) noexcept;

    mutable std::mutex mutex_;
    std::array<std::uint8_t, ImageSize> image_;
};

// The console a title starts on.
[[nodiscard]] ConsoleSettings& ConsoleStore() noexcept;

} // namespace cxbx::settings
