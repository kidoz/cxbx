#include "hw/console_settings.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <iterator>
#include <optional>

namespace cxbx::settings
{

namespace
{

constexpr std::uint32_t DwordSize = sizeof(std::uint32_t);
constexpr std::uint32_t BitsPerByte = 8u;
constexpr std::uint32_t ChecksumTarget = 0xFFFFFFFFu;

// The three sections of the image. Both settings sections start with a
// checksum dword: the sum of the section's dwords, with each carry added
// back, is FFFFFFFFh.
constexpr std::uint32_t EncryptedSectionOffset = 0x00u;
constexpr std::uint32_t EncryptedSectionSize = 0x30u;
constexpr std::uint32_t FactorySectionOffset = 0x30u;
constexpr std::uint32_t FactorySectionSize = 0x30u;
constexpr std::uint32_t UserSectionOffset = 0x60u;
constexpr std::uint32_t UserSectionSize = 0x60u;

// The indexes the kernel answers without a record table.
constexpr std::uint32_t GameRegionIndex = 0x104u;
constexpr std::uint32_t GameRegionOffset = 0x2Cu;
constexpr std::uint32_t EncryptedSectionIndex = 0xFFFEu;
constexpr std::uint32_t WholeImageIndex = 0xFFFFu;

struct SettingRecord
{
    std::uint32_t index;
    SettingType type;
    std::uint32_t size;
    std::uint32_t offset;
};

// The kernel's record tables: the index each record answers, its registry
// type, its size and its offset in its section. Both tables are the same in
// kernels 4627 and 5838. A factory index is 100h plus the record's index.
// Comments name the XC_* constant of the public headers.
constexpr SettingRecord FactoryRecords[]{
    { 0x000u, SettingType::Binary, 12u, 0x04u },                // XC_FACTORY_SERIAL_NUMBER
    { 0x001u, SettingType::Binary, 6u, 0x10u },                 // XC_FACTORY_ETHERNET_ADDR
    { 0x002u, SettingType::Binary, 16u, 0x18u },                // XC_FACTORY_ONLINE_KEY
    { 0x003u, SettingType::Dword, 4u, 0x28u },                  // XC_FACTORY_AV_REGION
    { 0x0FFu, SettingType::Binary, FactorySectionSize, 0x00u }, // XC_MAX_FACTORY
};

constexpr SettingRecord UserRecords[]{
    { 0x000u, SettingType::Dword, 4u, 0x04u },               // XC_TIMEZONE_BIAS
    { 0x001u, SettingType::Binary, 4u, 0x08u },              // XC_TZ_STD_NAME
    { 0x002u, SettingType::Binary, 4u, 0x18u },              // XC_TZ_STD_DATE
    { 0x003u, SettingType::Dword, 4u, 0x28u },               // XC_TZ_STD_BIAS
    { 0x004u, SettingType::Binary, 4u, 0x0Cu },              // XC_TZ_DLT_NAME
    { 0x005u, SettingType::Binary, 4u, 0x1Cu },              // XC_TZ_DLT_DATE
    { 0x006u, SettingType::Dword, 4u, 0x2Cu },               // XC_TZ_DLT_BIAS
    { 0x007u, SettingType::Dword, 4u, 0x30u },               // XC_LANGUAGE
    { 0x008u, SettingType::Dword, 4u, 0x34u },               // XC_VIDEO
    { 0x009u, SettingType::Dword, 4u, 0x38u },               // XC_AUDIO
    { 0x00Au, SettingType::Dword, 4u, 0x3Cu },               // XC_P_CONTROL_GAMES
    { 0x00Bu, SettingType::Dword, 4u, 0x40u },               // XC_P_CONTROL_PASSWORD
    { 0x00Cu, SettingType::Dword, 4u, 0x44u },               // XC_P_CONTROL_MOVIES
    { 0x00Du, SettingType::Dword, 4u, 0x48u },               // XC_ONLINE_IP_ADDRESS
    { 0x00Eu, SettingType::Dword, 4u, 0x4Cu },               // XC_ONLINE_DNS_ADDRESS
    { 0x00Fu, SettingType::Dword, 4u, 0x50u },               // XC_ONLINE_DEFAULT_GATEWAY_ADDRESS
    { 0x010u, SettingType::Dword, 4u, 0x54u },               // XC_ONLINE_SUBNET_ADDRESS
    { 0x011u, SettingType::Dword, 4u, 0x58u },               // XC_MISC
    { 0x012u, SettingType::Dword, 4u, 0x5Cu },               // XC_DVD_REGION
    { 0x0FFu, SettingType::Binary, UserSectionSize, 0x00u }, // XC_MAX_OS
};

// Only clock, language, display, sound and dashboard flags cross sessions.
// Never serialize the EEPROM, parental controls or network configuration.
constexpr std::array PreferenceIndexes{ 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 0x11u };
constexpr std::uint32_t PreferenceVersion = 0x31505843u; // CXP1
using Preferences = std::array<std::uint32_t, PreferenceIndexes.size() + 2>;

constexpr std::uint32_t PreferenceChecksum(const Preferences& words)
{
    std::uint32_t hash = 2166136261u;
    for(std::size_t i = 0; i + 1 < words.size(); ++i)
        hash = (hash ^ words[i]) * 16777619u;
    return hash;
}

struct ImageDword
{
    std::uint32_t offset;
    std::uint32_t value;
};

// The image the default console starts with, one dword per line. Every line
// carries the evidence behind its value:
//   E  the default console xemu generates
//   W  the public description of the EEPROM layout
//   C  chosen here; the line says on what basis
// A dword no line names is zero, the value of an unconfigured console.
constexpr ImageDword DefaultDwords[]{
    // Encrypted section. The hash, the confounder and the hard-disk key are
    // not modelled and read as zero.
    { 0x2Cu, 0x00000001u }, // E game region, North America (XC_GAME_REGION_NA); 2 is Japan, 4 Europe, 80000000h manufacturing
    // Factory section
    { 0x40u, 0x58F25000u }, // C Ethernet address 00:50:F2:58:42:58: the vendor prefix is W, the rest chosen here
    { 0x44u, 0x00005842u }, // C
    { 0x58u, 0x00400100u }, // E video standard, NTSC_M in bits 8-15; 00400200h is NTSC_J, 00800300h PAL_I
    // User section
    { 0x64u, 0x00000000u }, // E time zone: no bias from GMT, no daylight saving (indexes 00h-06h)
    { 0x90u, 0x00000001u }, // E XC_LANGUAGE_ENGLISH
    { 0x94u, 0x00000000u }, // E video flags
    { 0x98u, 0x00000000u }, // E audio flags: stereo
    { 0x9Cu, 0x00000000u }, // E game parental control
};

constexpr std::uint32_t ReadDword(
    const std::array<std::uint8_t, ImageSize>& image, std::uint32_t offset)
{
    return std::uint32_t{ image[offset] } |
           (std::uint32_t{ image[offset + 1u] } << BitsPerByte) |
           (std::uint32_t{ image[offset + 2u] } << (2u * BitsPerByte)) |
           (std::uint32_t{ image[offset + 3u] } << (3u * BitsPerByte));
}

constexpr void WriteDword(std::array<std::uint8_t, ImageSize>& image,
                          std::uint32_t offset, std::uint32_t value)
{
    for(std::uint32_t byte = 0; byte < DwordSize; ++byte)
    {
        image[offset + byte] =
            static_cast<std::uint8_t>(value >> (BitsPerByte * byte));
    }
}

// The kernel's section checksum: dwords added with each carry added back.
constexpr std::uint32_t SectionChecksum(
    const std::array<std::uint8_t, ImageSize>& image, std::uint32_t offset,
    std::uint32_t size)
{
    std::uint64_t sum = 0;
    for(std::uint32_t at = offset; at < offset + size; at += DwordSize)
    {
        sum += ReadDword(image, at);
    }
    // Adding the carry count to the low word can itself generate a carry.
    constexpr auto width = BitsPerByte * DwordSize;
    const auto folded = (sum & ChecksumTarget) + (sum >> width);
    return static_cast<std::uint32_t>((folded & ChecksumTarget) + (folded >> width));
}

constexpr std::array<std::uint8_t, ImageSize> MakeDefaultImage()
{
    std::array<std::uint8_t, ImageSize> image{};
    for(const ImageDword& dword : DefaultDwords)
    {
        WriteDword(image, dword.offset, dword.value);
    }
    WriteDword(image, FactorySectionOffset, ~SectionChecksum(image, FactorySectionOffset, FactorySectionSize));
    WriteDword(image, UserSectionOffset, ~SectionChecksum(image, UserSectionOffset, UserSectionSize));
    return image;
}

// Building the image at compile time also rejects a line that would run past
// the end of the image.
constexpr std::array<std::uint8_t, ImageSize> DefaultImage = MakeDefaultImage();

static_assert(SectionChecksum(DefaultImage, FactorySectionOffset, FactorySectionSize) == ChecksumTarget,
              "the default factory section does not checksum");
static_assert(SectionChecksum(DefaultImage, UserSectionOffset, UserSectionSize) == ChecksumTarget,
              "the default user section does not checksum");

constexpr bool RecordsFit(const SettingRecord* records, std::size_t count,
                          std::uint32_t sectionSize)
{
    for(std::size_t index = 0; index < count; ++index)
    {
        if(records[index].offset > sectionSize ||
           records[index].size > sectionSize - records[index].offset)
        {
            return false;
        }
    }
    return true;
}

static_assert(RecordsFit(FactoryRecords, std::size(FactoryRecords), FactorySectionSize),
              "a factory record runs past the factory section");
static_assert(RecordsFit(UserRecords, std::size(UserRecords), UserSectionSize),
              "a user record runs past the user section");

constexpr const SettingRecord* FindRecord(const SettingRecord* records,
                                          std::size_t count,
                                          std::uint32_t index)
{
    for(std::size_t position = 0; position < count; ++position)
    {
        if(records[position].index == index)
        {
            return &records[position];
        }
    }
    return nullptr;
}

// What an index names in the image.
struct LocatedSetting
{
    SettingType type;
    std::uint32_t size;
    std::uint32_t offset;
    // The kernel reports ResultLength before it measures the buffer for its
    // three special indexes, and only a record query zeroes the buffer.
    bool reportsLengthFirst;
    bool zeroFills;
};

constexpr std::optional<LocatedSetting> LocateSetting(std::uint32_t index)
{
    switch(index)
    {
        case GameRegionIndex:
            return LocatedSetting{ SettingType::Dword, DwordSize, GameRegionOffset, true, false };
        case EncryptedSectionIndex:
            return LocatedSetting{ SettingType::Binary, EncryptedSectionSize, EncryptedSectionOffset, true, false };
        case WholeImageIndex:
            return LocatedSetting{ SettingType::Binary, ImageSize, 0u, true, false };
        default:
            break;
    }

    const bool factory = index > 0xFFu && index <= 0x1FFu;
    const SettingRecord* record =
        factory ? FindRecord(FactoryRecords, std::size(FactoryRecords), index - 0x100u)
                : FindRecord(UserRecords, std::size(UserRecords), index);
    if(record == nullptr)
    {
        return std::nullopt;
    }
    return LocatedSetting{ record->type, record->size,
                           (factory ? FactorySectionOffset : UserSectionOffset) + record->offset,
                           false, true };
}

} // namespace

ConsoleSettings::ConsoleSettings() noexcept : image_(DefaultImage)
{
}

void ConsoleSettings::Reset() noexcept
{
    const std::lock_guard<std::mutex> lock(mutex_);
    preferences_.clear();
    image_ = DefaultImage;
}

bool ConsoleSettings::AttachPreferences(const std::string& root)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    preferences_ = (std::filesystem::path(root) / "dashboard.prefs").string();
    std::ifstream file(preferences_, std::ios::binary);
    if(!file)
    {
        std::error_code error;
        return !std::filesystem::exists(preferences_, error) && !error;
    }
    Preferences words{};
    if(!file.read(reinterpret_cast<char*>(words.data()), sizeof(words)) || file.peek() != EOF ||
       words.front() != PreferenceVersion || words.back() != PreferenceChecksum(words))
        return false;

    std::size_t slot = 1;
    for(const auto index : PreferenceIndexes)
        WriteDword(image_, UserSectionOffset + UserRecords[index].offset, words[slot++]);
    RefreshChecksum(UserSectionOffset, UserSectionSize);
    return true;
}

void ConsoleSettings::SavePreferences() const
{
    Preferences words{ PreferenceVersion };
    std::size_t slot = 1;
    for(const auto index : PreferenceIndexes)
        words[slot++] = ReadDword(image_, UserSectionOffset + UserRecords[index].offset);
    words.back() = PreferenceChecksum(words);

    const auto temp = preferences_ + ".tmp";
    std::ofstream file(temp, std::ios::binary);
    file.write(reinterpret_cast<const char*>(words.data()), sizeof(words));
    file.close();
    std::error_code error;
    if(file)
        std::filesystem::rename(temp, preferences_, error);
    if(!file || error)
    {
        std::fprintf(stderr, "Could not save dashboard preferences to %s\n", preferences_.c_str());
        std::filesystem::remove(temp, error);
    }
}

std::uint16_t ConsoleSettings::ReadEeprom(std::uint8_t offset, bool word) const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto next = static_cast<std::uint8_t>(offset + 1u);
    return static_cast<std::uint16_t>(image_[offset] | (word ? static_cast<unsigned>(image_[next]) << 8u : 0u));
}

void ConsoleSettings::WriteEeprom(std::uint8_t offset, bool word, std::uint16_t value)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    image_[offset] = static_cast<std::uint8_t>(value);
    if(word)
    {
        // Model the EEPROM address counter as eight bits.
        image_[static_cast<std::uint8_t>(offset + 1u)] = static_cast<std::uint8_t>(value >> 8u);
    }
}

void ConsoleSettings::RefreshChecksum(std::uint32_t offset,
                                      std::uint32_t size) noexcept
{
    // The checksum dword is part of the section it covers and is left at
    // zero while the sum is taken.
    WriteDword(image_, offset, 0u);
    WriteDword(image_, offset, ~SectionChecksum(image_, offset, size));
}

SettingStatus ConsoleSettings::Query(std::uint32_t index,
                                     std::uint32_t* type, std::uint8_t* value,
                                     std::uint32_t value_length,
                                     std::uint32_t* result_length) const
{
    const std::lock_guard<std::mutex> lock(mutex_);
    const std::optional<LocatedSetting> setting = LocateSetting(index);
    if(!setting.has_value())
    {
        return SettingStatus::NameNotFound;
    }

    if(setting->reportsLengthFirst && result_length != nullptr)
    {
        *result_length = setting->size;
    }

    if(value_length < setting->size)
    {
        return SettingStatus::BufferTooSmall;
    }

    if(type != nullptr)
    {
        *type = static_cast<std::uint32_t>(setting->type);
    }

    if(!setting->reportsLengthFirst && result_length != nullptr)
    {
        *result_length = setting->size;
    }

    if(value != nullptr)
    {
        if(setting->zeroFills)
        {
            std::fill_n(value, value_length, std::uint8_t{ 0u });
        }
        std::memcpy(value, image_.data() + static_cast<std::size_t>(setting->offset), setting->size);
    }
    return SettingStatus::Success;
}

SettingStatus ConsoleSettings::Save(std::uint32_t index,
                                    const std::uint8_t* value,
                                    std::uint32_t value_length)
{
    const std::lock_guard<std::mutex> lock(mutex_);
    if(index == WholeImageIndex)
    {
        // The caller supplies a complete image, checksums included.
        if(value_length != ImageSize)
        {
            return SettingStatus::InvalidParameter;
        }
        if(value != nullptr)
        {
            std::memcpy(image_.data(), value, ImageSize);
        }
        return SettingStatus::Success;
    }

    // Only user settings can be saved; the factory records are read-only.
    const SettingRecord* record =
        index <= 0xFFu ? FindRecord(UserRecords, std::size(UserRecords), index) : nullptr;
    if(record == nullptr)
    {
        return SettingStatus::NameNotFound;
    }
    if(value_length > record->size)
    {
        return SettingStatus::InvalidParameter;
    }

    // The record's whole slot is cleared before the new value lands in it.
    const std::size_t slot = UserSectionOffset + record->offset;
    std::fill_n(image_.begin() + static_cast<std::ptrdiff_t>(slot), record->size, std::uint8_t{ 0u });
    if(value != nullptr)
    {
        std::memcpy(image_.data() + slot, value, value_length);
    }
    RefreshChecksum(UserSectionOffset, UserSectionSize);
    if(!preferences_.empty() && (index == 0xFFu || std::ranges::find(PreferenceIndexes, index) != PreferenceIndexes.end()))
        SavePreferences();
    return SettingStatus::Success;
}

ConsoleSettings& ConsoleStore() noexcept
{
    static ConsoleSettings store;
    return store;
}

} // namespace cxbx::settings
