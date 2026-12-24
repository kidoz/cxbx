// Host coverage for the console's non-volatile settings store behind
// ExQueryNonVolatileSetting and ExSaveNonVolatileSetting: the default console,
// the retail kernel's record tables, its status codes and buffer rules, the
// section checksum, saves and the shared SMBus EEPROM. The linked device
// checks cover the SMC separately from the guest ABI.
#include "hw/console_settings.h"
#include "hw/console_smbus.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <chrono>

namespace
{

using cxbx::settings::ConsoleSettings;
using cxbx::settings::SettingStatus;
using cxbx::settings::SettingType;

constexpr std::uint32_t DwordType = static_cast<std::uint32_t>(SettingType::Dword);
constexpr std::uint32_t BinaryType = static_cast<std::uint32_t>(SettingType::Binary);
constexpr std::uint32_t Sentinel = 0xA5A5A5A5u;

// Index names of the public headers.
constexpr std::uint32_t XcLanguage = 0x007u;
constexpr std::uint32_t XcMaxOs = 0x0FFu;
constexpr std::uint32_t XcFactoryAvRegion = 0x103u;
constexpr std::uint32_t XcFactoryGameRegion = 0x104u;
constexpr std::uint32_t XcMaxFactory = 0x1FFu;
constexpr std::uint32_t XcEncryptedSection = 0xFFFEu;
constexpr std::uint32_t XcMaxAll = 0xFFFFu;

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

const char* StatusName(SettingStatus status) noexcept
{
    switch(status)
    {
        case SettingStatus::Success:
            return "Success";
        case SettingStatus::NameNotFound:
            return "NameNotFound";
        case SettingStatus::BufferTooSmall:
            return "BufferTooSmall";
        case SettingStatus::InvalidParameter:
            return "InvalidParameter";
    }
    return "?";
}

bool ExpectStatus(SettingStatus actual, SettingStatus expected,
                  const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected %s, got %s\n", message,
                 StatusName(expected), StatusName(actual));
    return false;
}

bool ExpectBytes(const std::uint8_t* actual, const std::uint8_t* expected,
                 std::size_t count, const char* message) noexcept
{
    if(std::memcmp(actual, expected, count) == 0)
    {
        return true;
    }

    std::fprintf(stderr, "%s: unexpected byte sequence\n  expected:", message);
    for(std::size_t byte = 0; byte < count; ++byte)
    {
        std::fprintf(stderr, " %02X", expected[byte]);
    }
    std::fprintf(stderr, "\n  actual:  ");
    for(std::size_t byte = 0; byte < count; ++byte)
    {
        std::fprintf(stderr, " %02X", actual[byte]);
    }
    std::fprintf(stderr, "\n");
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

std::uint32_t DwordAt(const std::uint8_t* bytes) noexcept
{
    return std::uint32_t{ bytes[0] } | (std::uint32_t{ bytes[1] } << 8u) |
           (std::uint32_t{ bytes[2] } << 16u) |
           (std::uint32_t{ bytes[3] } << 24u);
}

// The kernel's section checksum, counted the way its code does: dwords
// added, each carry counted, the carries added back.
std::uint32_t SectionSum(const std::uint8_t* section, std::size_t size) noexcept
{
    std::uint32_t sum = 0;
    std::uint32_t carries = 0;
    for(std::size_t at = 0; at < size; at += 4)
    {
        const std::uint32_t dword = DwordAt(section + at);
        if(sum + dword < sum)
        {
            carries++;
        }
        sum += dword;
    }
    return sum + carries;
}

struct QueryResult
{
    SettingStatus status;
    std::uint32_t type;
    std::uint32_t length;
    std::uint32_t value;
};

// Queries four bytes. The out parameters start as sentinels, so a check can
// tell whether the call wrote them.
QueryResult QueryDword(const ConsoleSettings& store, std::uint32_t index)
{
    std::array<std::uint8_t, 4> value{ 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    QueryResult result{ SettingStatus::InvalidParameter, Sentinel, Sentinel, Sentinel };
    result.status = store.Query(index, &result.type, value.data(), 4u, &result.length);
    result.value = DwordAt(value.data());
    return result;
}

bool ExpectDwordSetting(const ConsoleSettings& store, std::uint32_t index,
                        std::uint32_t value, const char* message)
{
    const QueryResult result = QueryDword(store, index);
    return ExpectStatus(result.status, SettingStatus::Success, message) &&
           ExpectEqual(result.type, DwordType, message) &&
           ExpectEqual(result.length, 4u, message) &&
           ExpectEqual(result.value, value, message);
}

// Reads a whole section. Its bytes start as sentinels too.
bool ReadSection(const ConsoleSettings& store, std::uint32_t index,
                 std::uint32_t expectedType, std::uint8_t* section,
                 std::size_t size)
{
    std::uint32_t type = Sentinel;
    std::uint32_t length = Sentinel;
    std::memset(section, 0xA5, size);
    const SettingStatus status = store.Query(index, &type, section, static_cast<std::uint32_t>(size), &length);
    return ExpectStatus(status, SettingStatus::Success, "whole section read") &&
           ExpectEqual(type, expectedType, "whole section type") &&
           ExpectEqual(length, static_cast<std::uint32_t>(size), "whole section length");
}

struct RecordShape
{
    std::uint32_t index;
    std::uint32_t type;
    std::uint32_t size;
    std::uint32_t offset;
};

bool ExpectRecordIn(const ConsoleSettings& store, const RecordShape& record,
                    const std::uint8_t* section)
{
    std::array<std::uint8_t, 32> value{};
    std::memset(value.data(), 0xA5, value.size());
    std::uint32_t type = Sentinel;
    std::uint32_t length = Sentinel;
    if(!ExpectStatus(store.Query(record.index, &type, value.data(), static_cast<std::uint32_t>(value.size()), &length),
                     SettingStatus::Success, "record query") ||
       !ExpectEqual(type, record.type, "record type") ||
       !ExpectEqual(length, record.size, "record length"))
    {
        return false;
    }

    // The record is the slice of its section at the table's offset, and the
    // rest of the caller's buffer is zeroed.
    std::array<std::uint8_t, 32> expected{};
    std::memcpy(expected.data(), section + record.offset, record.size);
    return ExpectBytes(value.data(), expected.data(), value.size(),
                       "record bytes and zero fill");
}

bool ExpectDefaultConsole(const ConsoleSettings& store)
{
    if(!ExpectDwordSetting(store, XcFactoryGameRegion, 0x00000001u,
                           "default game region") ||
       !ExpectDwordSetting(store, XcFactoryAvRegion, 0x00400100u,
                           "default video standard") ||
       !ExpectDwordSetting(store, 0x007u, 0x00000001u, "default language") ||
       !ExpectDwordSetting(store, 0x008u, 0x00000000u, "default video flags") ||
       !ExpectDwordSetting(store, 0x009u, 0x00000000u, "default audio flags") ||
       !ExpectDwordSetting(store, 0x00Au, 0x00000000u, "default parental control") ||
       !ExpectDwordSetting(store, 0x011u, 0x00000000u, "default misc flags"))
    {
        return false;
    }

    // The time zone is unconfigured: indexes 00h to 06h read as zero.
    for(std::uint32_t index = 0; index <= 0x006u; ++index)
    {
        const QueryResult result = QueryDword(store, index);
        if(!ExpectStatus(result.status, SettingStatus::Success, "time zone query") ||
           !ExpectEqual(result.value, 0u, "time zone bias, rule or name"))
        {
            return false;
        }
    }

    // The Ethernet address: the vendor prefix and the chosen rest.
    std::array<std::uint8_t, 8> address{ 0xA5u, 0xA5u, 0xA5u, 0xA5u, 0xA5u, 0xA5u, 0xA5u, 0xA5u };
    std::uint32_t type = Sentinel;
    std::uint32_t length = Sentinel;
    if(!ExpectStatus(store.Query(0x101u, &type, address.data(), static_cast<std::uint32_t>(address.size()), &length),
                     SettingStatus::Success, "Ethernet address query") ||
       !ExpectEqual(type, BinaryType, "Ethernet address type") ||
       !ExpectEqual(length, 6u, "Ethernet address length"))
    {
        return false;
    }
    const std::uint8_t expectedAddress[]{ 0x00u, 0x50u, 0xF2u, 0x58u, 0x42u, 0x58u, 0x00u, 0x00u };
    return ExpectBytes(address.data(), expectedAddress, address.size(),
                       "default Ethernet address");
}

bool TestRecordTables(const ConsoleSettings& store)
{
    // The retail tables: each record is a slice of its section. The whole
    // sections come from the store, so the offsets are checked against them.
    std::array<std::uint8_t, 0x60> user{};
    std::array<std::uint8_t, 0x30> factory{};
    if(!ReadSection(store, XcMaxOs, BinaryType, user.data(), user.size()) ||
       !ReadSection(store, XcMaxFactory, BinaryType, factory.data(), factory.size()))
    {
        std::fprintf(stderr, "whole sections do not read\n");
        return false;
    }

    constexpr RecordShape UserShapes[]{
        { 0x000u, DwordType, 4u, 0x04u },
        { 0x001u, BinaryType, 4u, 0x08u },
        { 0x002u, BinaryType, 4u, 0x18u },
        { 0x003u, DwordType, 4u, 0x28u },
        { 0x004u, BinaryType, 4u, 0x0Cu },
        { 0x005u, BinaryType, 4u, 0x1Cu },
        { 0x006u, DwordType, 4u, 0x2Cu },
        { 0x007u, DwordType, 4u, 0x30u },
        { 0x008u, DwordType, 4u, 0x34u },
        { 0x009u, DwordType, 4u, 0x38u },
        { 0x00Au, DwordType, 4u, 0x3Cu },
        { 0x00Bu, DwordType, 4u, 0x40u },
        { 0x00Cu, DwordType, 4u, 0x44u },
        { 0x00Du, DwordType, 4u, 0x48u },
        { 0x00Eu, DwordType, 4u, 0x4Cu },
        { 0x00Fu, DwordType, 4u, 0x50u },
        { 0x010u, DwordType, 4u, 0x54u },
        { 0x011u, DwordType, 4u, 0x58u },
        { 0x012u, DwordType, 4u, 0x5Cu },
    };
    constexpr RecordShape FactoryShapes[]{
        { 0x100u, BinaryType, 12u, 0x04u },
        { 0x101u, BinaryType, 6u, 0x10u },
        { 0x102u, BinaryType, 16u, 0x18u },
        { 0x103u, DwordType, 4u, 0x28u },
    };

    for(const RecordShape& record : UserShapes)
    {
        if(!ExpectRecordIn(store, record, user.data()))
        {
            std::fprintf(stderr, "user record %03Xh\n", record.index);
            return false;
        }
    }
    for(const RecordShape& record : FactoryShapes)
    {
        if(!ExpectRecordIn(store, record, factory.data()))
        {
            std::fprintf(stderr, "factory record %03Xh\n", record.index);
            return false;
        }
    }

    // The language sits in the user section, the video standard in the
    // factory section, and both sections checksum.
    const std::uint8_t language[]{ 0x01u, 0x00u, 0x00u, 0x00u };
    const std::uint8_t videoStandard[]{ 0x00u, 0x01u, 0x40u, 0x00u };
    return ExpectBytes(user.data() + 0x30u, language, 4, "language in the user section") &&
           ExpectBytes(factory.data() + 0x28u, videoStandard, 4,
                       "video standard in the factory section") &&
           ExpectEqual(SectionSum(user.data(), user.size()), 0xFFFFFFFFu,
                       "user section checksum") &&
           ExpectEqual(SectionSum(factory.data(), factory.size()), 0xFFFFFFFFu,
                       "factory section checksum");
}

bool TestWholeImage(const ConsoleSettings& store)
{
    std::array<std::uint8_t, 0x100> image{};
    if(!ReadSection(store, XcMaxAll, BinaryType, image.data(), image.size()))
    {
        std::fprintf(stderr, "the whole image does not read\n");
        return false;
    }

    // The sections sit back to back: the encrypted one, then the factory
    // and user sections with their checksums, then zeros.
    std::array<std::uint8_t, 0x30> encrypted{};
    if(!ReadSection(store, XcEncryptedSection, BinaryType, encrypted.data(), encrypted.size()))
    {
        std::fprintf(stderr, "the encrypted section does not read\n");
        return false;
    }

    const std::uint8_t region[]{ 0x01u, 0x00u, 0x00u, 0x00u };
    std::array<std::uint8_t, 0x40> zeros{};
    return ExpectBytes(encrypted.data(), image.data(), encrypted.size(),
                       "encrypted section is the start of the image") &&
           ExpectBytes(image.data() + 0x2Cu, region, 4, "game region in the image") &&
           ExpectEqual(SectionSum(image.data() + 0x30u, 0x30u), 0xFFFFFFFFu,
                       "factory checksum in the image") &&
           ExpectEqual(SectionSum(image.data() + 0x60u, 0x60u), 0xFFFFFFFFu,
                       "user checksum in the image") &&
           ExpectBytes(image.data() + 0xC0u, zeros.data(), zeros.size(),
                       "the last 40h bytes are zero");
}

bool TestUnknownIndexes(const ConsoleSettings& store)
{
    // Everything outside the tables and the three special indexes is not
    // found, and nothing is written.
    constexpr std::uint32_t Unknown[]{
        0x013u,
        0x014u,
        0x0FEu,
        0x105u,
        0x106u,
        0x1FEu,
        0x200u,
        0x201u,
        0x1000u,
        0x10000u,
        0xFFFDu,
        0xFFFFFFFFu,
    };
    for(const std::uint32_t index : Unknown)
    {
        std::array<std::uint8_t, 16> value{};
        std::memset(value.data(), 0xA5, value.size());
        std::uint32_t type = Sentinel;
        std::uint32_t length = Sentinel;
        const std::array<std::uint8_t, 16> untouched = value;
        if(!ExpectStatus(store.Query(index, &type, value.data(), static_cast<std::uint32_t>(value.size()), &length),
                         SettingStatus::NameNotFound, "unknown index") ||
           !ExpectEqual(type, Sentinel, "unknown index leaves the type") ||
           !ExpectEqual(length, Sentinel, "unknown index leaves the length") ||
           !ExpectBytes(value.data(), untouched.data(), value.size(),
                        "unknown index leaves the value"))
        {
            return false;
        }
    }
    return true;
}

bool TestBufferTooSmall(const ConsoleSettings& store)
{
    // A record query measures the buffer before it writes anything.
    std::array<std::uint8_t, 4> value{};
    std::memset(value.data(), 0xA5, value.size());
    std::uint32_t type = Sentinel;
    std::uint32_t length = Sentinel;
    if(!ExpectStatus(store.Query(XcLanguage, &type, value.data(), 3u, &length),
                     SettingStatus::BufferTooSmall, "three bytes for a dword") ||
       !ExpectEqual(type, Sentinel, "a short buffer leaves the type") ||
       !ExpectEqual(length, Sentinel, "a short buffer leaves the length") ||
       !ExpectTrue(value[0] == 0xA5u, "a short buffer leaves the value"))
    {
        return false;
    }
    if(!ExpectStatus(store.Query(XcLanguage, &type, value.data(), 0u, &length),
                     SettingStatus::BufferTooSmall, "no bytes for a dword"))
    {
        return false;
    }
    if(!ExpectStatus(store.Query(0x101u, nullptr, value.data(), 5u, nullptr),
                     SettingStatus::BufferTooSmall, "five bytes for six"))
    {
        return false;
    }

    // The three special indexes report the length first.
    struct LengthFirst
    {
        std::uint32_t index;
        std::uint32_t size;
    };
    constexpr LengthFirst Cases[]{
        { XcFactoryGameRegion, 4u },
        { XcEncryptedSection, 0x30u },
        { XcMaxAll, 0x100u },
    };
    for(const LengthFirst& one : Cases)
    {
        length = Sentinel;
        type = Sentinel;
        value[0] = 0xA5u;
        if(!ExpectStatus(store.Query(one.index, &type, value.data(), one.size - 1u, &length),
                         SettingStatus::BufferTooSmall, "a short buffer for a special index") ||
           !ExpectEqual(length, one.size, "the length is reported first") ||
           !ExpectEqual(type, Sentinel, "a short buffer leaves the type") ||
           !ExpectTrue(value[0] == 0xA5u, "a short buffer leaves the value"))
        {
            return false;
        }
    }
    return true;
}

bool TestZeroFill(const ConsoleSettings& store)
{
    // A record query zeroes the caller's whole buffer, then copies the
    // record. A special index copies its bytes and leaves the rest alone.
    std::array<std::uint8_t, 16> value{};
    std::memset(value.data(), 0xA5, value.size());
    std::array<std::uint8_t, 16> expected{};
    expected[0] = 0x01u;
    if(!ExpectStatus(store.Query(XcLanguage, nullptr, value.data(), static_cast<std::uint32_t>(value.size()), nullptr),
                     SettingStatus::Success, "language into sixteen bytes") ||
       !ExpectBytes(value.data(), expected.data(), value.size(),
                    "record query zeroes the buffer"))
    {
        return false;
    }

    // The game region is 1: four bytes are written and the rest keeps the
    // sentinel.
    std::memset(value.data(), 0xA5, value.size());
    std::memset(expected.data(), 0xA5, expected.size());
    expected[0] = 0x01u;
    expected[1] = 0x00u;
    expected[2] = 0x00u;
    expected[3] = 0x00u;
    if(!ExpectStatus(store.Query(XcFactoryGameRegion, nullptr, value.data(), static_cast<std::uint32_t>(value.size()), nullptr),
                     SettingStatus::Success, "game region into sixteen bytes"))
    {
        return false;
    }
    return ExpectBytes(value.data(), expected.data(), value.size(),
                       "special index does not zero the buffer");
}

bool TestNullPointers(const ConsoleSettings& store)
{
    // The optional out parameters may be null; a null value is not written.
    std::array<std::uint8_t, 4> value{};
    std::memset(value.data(), 0xA5, value.size());
    std::array<std::uint8_t, 4> untouched{};
    std::memset(untouched.data(), 0xA5, untouched.size());
    std::uint32_t type = Sentinel;
    std::uint32_t length = Sentinel;
    return ExpectStatus(store.Query(XcLanguage, &type, value.data(), 4u, nullptr),
                        SettingStatus::Success, "query without a length") &&
           ExpectEqual(type, DwordType, "query without a length writes the type") &&
           ExpectStatus(store.Query(XcLanguage, nullptr, nullptr, 4u, &length),
                        SettingStatus::Success, "query without a value") &&
           ExpectEqual(length, 4u, "query without a value writes the length") &&
           ExpectStatus(store.Query(0x013u, nullptr, untouched.data(), 4u, nullptr),
                        SettingStatus::NameNotFound, "unknown index") &&
           ExpectTrue(untouched[0] == 0xA5u, "an unknown index writes nothing");
}

bool TestSmbus()
{
    ConsoleSettings store;
    cxbx::hw::ConsoleSmbus bus(store);
    const std::uint8_t language = 5;
    if(!ExpectTrue(store.Save(XcLanguage, &language, 1) == SettingStatus::Success, "save language") ||
       !ExpectTrue(bus.Read(0xA9, 0x90, true) == 5, "record save visible to SMBus") ||
       !ExpectTrue(bus.Write(0xA8, 0x90, true, 0x1234), "write EEPROM word") ||
       !ExpectTrue(bus.Read(0xA8, 0x91, false) == 0x12, "word high byte") ||
       !ExpectTrue(bus.Write(0xA9, 0x90, false, 0xFF06), "write low byte with read bit set") ||
       !ExpectDwordSetting(store, XcLanguage, 0x1206, "SMBus write visible to record query") ||
       !ExpectTrue(bus.Write(0xA8, 0xFF, true, 0xABCD), "last EEPROM byte") ||
       !ExpectTrue(bus.Read(0xA9, 0, false) == 0xAB, "wrapped EEPROM byte") ||
       !ExpectTrue(bus.Read(0xA9, 0xFF, true) == 0xABCD, "wrapped EEPROM word"))
    {
        return false;
    }

    store.Reset();
    if(!ExpectTrue(bus.Read(0xA9, 0x90, false) == 1, "reset visible to bus") ||
       !ExpectTrue(bus.Read(0x21, 1, false) == 'P', "PIC version first byte") ||
       !ExpectTrue(bus.Read(0x20, 1, false) == '0', "PIC version second byte") ||
       !ExpectTrue(bus.Read(0x21, 1, false) == '5', "PIC version third byte") ||
       !ExpectTrue(bus.Read(0x21, 1, false) == 'P', "PIC version wraps") ||
       !ExpectTrue(bus.Write(0x20, 1, false, 0) && bus.Read(0x21, 1, false) == 'P',
                   "PIC version reset") ||
       !ExpectTrue(bus.Write(0x20, 0x0E, false, 0x34) && bus.Read(0x21, 0x0F, false) == 0x34,
                   "SMC error code read port") ||
       !ExpectTrue(bus.Write(0x20, 0x1B, false, 0xAB12), "write SMC scratch") ||
       !ExpectTrue(bus.Read(0x21, 0x1B, false) == 0x12, "byte scratch") ||
       !ExpectTrue(bus.Read(0xA9, 0x1B, false) == 0, "SMC and EEPROM independent"))
    {
        return false;
    }

    bus.EnableSecureTrayEject();
    bus.EnableSecureTrayEject();
    return ExpectTrue(bus.ResetOnEject(), "secure mode survives repeated enables") &&
           ExpectTrue(!bus.Read(0x21, 0x1B, true), "unsupported PIC word") &&
           ExpectTrue(!bus.Write(0x44, 0x1B, false, 0), "absent device write") &&
           ExpectTrue(!bus.Read(0x45, 0x1B, false), "absent device read") &&
           ExpectTrue(bus.Read(0x21, 0x1B, false) == 0x12, "failed writes preserve scratch");
}

bool TestSave(const ConsoleSettings& defaultStore, ConsoleSettings& store)
{
    ConsoleSettings carryStore;
    const std::uint8_t allBits[]{ 0xFF, 0xFF, 0xFF, 0xFF };
    std::array<std::uint8_t, 0x60> section{};
    if(!ExpectStatus(carryStore.Save(0x0Du, allBits, 4), SettingStatus::Success, "save address") ||
       !ExpectStatus(carryStore.Save(0x10u, allBits, 4), SettingStatus::Success, "save subnet") ||
       !ReadSection(carryStore, XcMaxOs, BinaryType, section.data(), section.size()) ||
       !ExpectEqual(SectionSum(section.data(), section.size()), 0xFFFFFFFFu, "second checksum carry"))
    {
        return false;
    }

    const std::uint8_t german[]{ 0x03u, 0x00u, 0x00u, 0x00u };
    if(!ExpectStatus(store.Save(XcLanguage, german, 4u), SettingStatus::Success,
                     "save the language") ||
       !ExpectDwordSetting(store, XcLanguage, 3u, "saved language") ||
       !ExpectDwordSetting(defaultStore, XcLanguage, 1u,
                           "another store is not touched"))
    {
        return false;
    }

    // A save keeps the section checksum valid and touches nothing else.
    std::array<std::uint8_t, 0x60> user{};
    if(!ReadSection(store, XcMaxOs, BinaryType, user.data(), user.size()) ||
       !ExpectEqual(SectionSum(user.data(), user.size()), 0xFFFFFFFFu,
                    "user section checksum after a save"))
    {
        return false;
    }

    // The record's whole slot is cleared before a shorter value lands in it.
    const std::uint8_t wide[]{ 0x44u, 0x33u, 0x22u, 0x11u };
    const std::uint8_t shortValue[]{ 0xAAu, 0xBBu };
    if(!ExpectStatus(store.Save(XcLanguage, wide, 4u), SettingStatus::Success, "save four bytes") ||
       !ExpectStatus(store.Save(XcLanguage, shortValue, 2u), SettingStatus::Success, "save two bytes") ||
       !ExpectDwordSetting(store, XcLanguage, 0x0000BBAAu, "a short save clears the slot"))
    {
        return false;
    }

    // The retail refusals.
    const std::uint8_t eight[8]{};
    const std::uint8_t six[6]{};
    if(!ExpectStatus(store.Save(XcLanguage, eight, 8u), SettingStatus::InvalidParameter,
                     "save more than the record holds") ||
       !ExpectDwordSetting(store, XcLanguage, 0x0000BBAAu, "a refused save changes nothing") ||
       !ExpectStatus(store.Save(XcFactoryGameRegion, german, 4u), SettingStatus::NameNotFound,
                     "the game region cannot be saved") ||
       !ExpectStatus(store.Save(XcFactoryAvRegion, german, 4u), SettingStatus::NameNotFound,
                     "the video standard cannot be saved") ||
       !ExpectStatus(store.Save(0x100u, six, 6u), SettingStatus::NameNotFound,
                     "factory records cannot be saved") ||
       !ExpectStatus(store.Save(XcEncryptedSection, six, 6u), SettingStatus::NameNotFound,
                     "the encrypted section cannot be saved") ||
       !ExpectStatus(store.Save(0x013u, german, 4u), SettingStatus::NameNotFound,
                     "an unknown index cannot be saved") ||
       !ExpectStatus(store.Save(0x200u, german, 4u), SettingStatus::NameNotFound,
                     "an index past the tables cannot be saved") ||
       !ExpectStatus(store.Save(XcMaxAll, six, 6u), SettingStatus::InvalidParameter,
                     "the whole image takes 256 bytes or none"))
    {
        return false;
    }

    // Saving the user section replaces it, checksum aside.
    std::array<std::uint8_t, 0x60> replacement{};
    replacement[0x30u] = 0x02u;
    if(!ExpectStatus(store.Save(XcMaxOs, replacement.data(), static_cast<std::uint32_t>(replacement.size())),
                     SettingStatus::Success, "save the user section") ||
       !ExpectDwordSetting(store, XcLanguage, 2u, "language of the saved section"))
    {
        return false;
    }

    // Saving the whole image replaces everything, as given.
    std::array<std::uint8_t, 0x100> image{};
    image[0x58u] = 0x00u;
    image[0x59u] = 0x02u;
    image[0x5Au] = 0x40u;
    image[0x5Bu] = 0x00u;
    if(!ExpectStatus(store.Save(XcMaxAll, image.data(), static_cast<std::uint32_t>(image.size())),
                     SettingStatus::Success, "save the whole image") ||
       !ExpectDwordSetting(store, XcFactoryAvRegion, 0x00400200u,
                           "video standard of the saved image") ||
       !ExpectDwordSetting(store, XcFactoryGameRegion, 0u,
                           "game region of the saved image") ||
       !ExpectStatus(store.Query(XcMaxOs, nullptr, nullptr, 0x60u, nullptr),
                     SettingStatus::Success, "the user section still reads"))
    {
        return false;
    }
    return true;
}

bool TestReset(ConsoleSettings& store)
{
    store.Reset();
    if(!ExpectTrue(ExpectDefaultConsole(store), "reset restores the default console"))
    {
        return false;
    }
    ConsoleSettings fresh{};
    std::array<std::uint8_t, 0x100> image{};
    std::array<std::uint8_t, 0x100> freshImage{};
    return ReadSection(store, XcMaxAll, BinaryType, image.data(), image.size()) &&
           ReadSection(fresh, XcMaxAll, BinaryType, freshImage.data(), freshImage.size()) &&
           ExpectBytes(image.data(), freshImage.data(), image.size(),
                       "a reset store matches a fresh store");
}

bool TestPreferences()
{
    const auto root = std::filesystem::temp_directory_path() /
                      ("cxbx-settings-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if(!std::filesystem::create_directory(root))
        return false;
    const auto path = root / "dashboard.prefs";
    ConsoleSettings writer, reader, fresh;
    const std::uint8_t german[]{ 3u, 0u, 0u, 0u };
    const bool saved = writer.AttachPreferences(root.string()) &&
                       writer.Save(0xBu, german, 4) == SettingStatus::Success &&
                       writer.Save(0x11u, german, 4) == SettingStatus::Success &&
                       writer.Save(XcLanguage, german, 4) == SettingStatus::Success &&
                       reader.AttachPreferences(root.string()) &&
                       ExpectDwordSetting(reader, XcLanguage, 3, "persist language") &&
                       ExpectDwordSetting(reader, 0x11u, 3, "persist dashboard flags") &&
                       ExpectDwordSetting(reader, 0xBu, 0, "exclude parental code") &&
                       ExpectDwordSetting(fresh, XcLanguage, 1, "keep defaults isolated");
    std::fstream(path, std::ios::binary | std::ios::in | std::ios::out).seekp(4).put('x');
    const bool corrupt = !fresh.AttachPreferences(root.string()) && ExpectDefaultConsole(fresh);
    std::ofstream(path, std::ios::binary).put('x');
    const bool truncated = !fresh.AttachPreferences(root.string()) && ExpectDefaultConsole(fresh);
    std::filesystem::remove(path);
    std::filesystem::remove(root);
    return ExpectTrue(saved && corrupt && truncated, "dashboard preferences");
}

bool TestConsoleStore()
{
    ConsoleSettings& store = cxbx::settings::ConsoleStore();
    if(!ExpectTrue(&store == &cxbx::settings::ConsoleStore(), "ConsoleStore is one store") ||
       !ExpectTrue(ExpectDefaultConsole(store), "the console store starts as the default console"))
    {
        return false;
    }

    const std::uint8_t japanese[]{ 0x02u, 0x00u, 0x00u, 0x00u };
    if(!ExpectStatus(store.Save(XcLanguage, japanese, 4u), SettingStatus::Success,
                     "save into the console store"))
    {
        return false;
    }
    store.Reset();
    return ExpectDwordSetting(store, XcLanguage, 1u, "console store resets");
}

} // namespace

int main() noexcept
{
    ConsoleSettings store{};

    if(!ExpectTrue(ExpectDefaultConsole(store), "a fresh store is the default console"))
    {
        return 1;
    }

    if(!TestRecordTables(store) || !TestWholeImage(store) ||
       !TestUnknownIndexes(store) || !TestBufferTooSmall(store) ||
       !TestZeroFill(store) || !TestNullPointers(store))
    {
        return 1;
    }

    // The save tests change the store; the reset test restores it.
    ConsoleSettings untouched{};
    if(!TestSave(untouched, store) || !TestReset(store) || !TestConsoleStore() || !TestSmbus() || !TestPreferences())
    {
        return 1;
    }

    return 0;
}
