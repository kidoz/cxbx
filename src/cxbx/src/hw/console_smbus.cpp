#include "hw/console_smbus.h"

#include <string_view>

namespace cxbx::hw
{
namespace
{
constexpr std::uint8_t Eeprom = 0xA8;
// Retail 1.1 PIC register map and version sequence: https://xboxdevwiki.net/PIC
constexpr std::string_view PicVersion = "P05";
constexpr std::uint8_t ResetOnEjectCommand = 0x19;
} // namespace

std::optional<std::uint16_t> ConsoleSmbus::Read(std::uint8_t address,
                                               std::uint8_t command, bool word)
{
    const auto device = address & 0xFEu;
    if(device == Eeprom)
    {
        return store_.ReadEeprom(command, word);
    }
    if(device != Smc || word)
    {
        return std::nullopt;
    }

    const std::lock_guard lock(mutex_);
    switch(command)
    {
        case 0x01:
        {
            const auto value = PicVersion[versionIndex_];
            versionIndex_ = static_cast<std::uint8_t>((versionIndex_ + 1u) % PicVersion.size());
            return static_cast<std::uint8_t>(value);
        }
        case 0x03:
            return TrayState;
        case 0x04:
            return StandardAvPack;
        case 0x0F:
            return errorCode_;
        case 0x1B:
            return scratch_;
        default:
            return std::nullopt;
    }
}

bool ConsoleSmbus::Write(std::uint8_t address, std::uint8_t command,
                        bool word, std::uint16_t value)
{
    const auto device = address & 0xFEu;
    if(device == Eeprom)
    {
        store_.WriteEeprom(command, word, value);
        return true;
    }
    if(device != Smc || word)
    {
        return false;
    }

    const auto byte = static_cast<std::uint8_t>(value);
    const std::lock_guard lock(mutex_);
    switch(command)
    {
        case 0x01:
            versionIndex_ = 0;
            return true;
        case 0x0E:
            errorCode_ = byte;
            return true;
        case ResetOnEjectCommand:
            resetOnEject_ = byte == 0;
            return true;
        case 0x1B:
            scratch_ = byte;
            return true;
        default:
            return false;
    }
}

void ConsoleSmbus::EnableSecureTrayEject()
{
    // The kernel issues this byte write synchronously. The emulated PIC
    // is always present, so the retail retry loop is unnecessary.
    (void)Write(Smc, ResetOnEjectCommand, false, 0);
}

bool ConsoleSmbus::ResetOnEject() const
{
    const std::lock_guard lock(mutex_);
    return resetOnEject_;
}

} // namespace cxbx::hw
