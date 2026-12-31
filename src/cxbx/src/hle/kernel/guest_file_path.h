// Translation of guest NtCreateFile path names into bounded relative host paths.
//
// The guest path is first copied out of guest memory with a length cap. This
// helper applies the emulator's drive and partition mappings, strips the
// wildcard suffix a directory query names, rejects paths that would leave the
// mapped root, and normalizes `.` and `..` components. The host wrapper only
// passes the resulting relative path with a confined root handle.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cxbx::kernel
{

inline constexpr std::size_t GuestFilePathCapacity = 1024;
inline constexpr std::size_t GuestFilePathMaxComponents = 128;

// The caller checks guest readability first. The counted bytes need no NUL.
[[nodiscard]] inline bool CopyFileName(const char* bytes, std::size_t length,
                                       std::size_t maximum, char* output,
                                       std::size_t capacity) noexcept
{
    if(!bytes || !output || length > maximum || length >= capacity ||
       std::memchr(bytes, 0, length))
    {
        return false;
    }
    std::memcpy(output, bytes, length);
    output[length] = '\0';
    return true;
}

// The host directory a guest path maps to. None means the caller keeps its
// existing (validated) root directory handle.
enum class GuestFileRoot : std::uint8_t
{
    None,
    XbeDirectory,
    UserPartition,
    SystemPartition,
    TData,
    UData,
    Partition5,
    ZCache,
    NCache,
    XCache,
    YCache,
};

struct GuestFilePathTranslation
{
    bool valid = false;
    GuestFileRoot root = GuestFileRoot::None;
    bool is_partition_root = false;
    bool trailing_separator = false;
    bool wildcard_truncated = false;
};

[[nodiscard]] constexpr bool IsPathSeparator(char character) noexcept
{
    return character == '\\' || character == '/';
}

[[nodiscard]] constexpr char AsciiUpper(char character) noexcept
{
    return (character >= 'a' && character <= 'z')
               ? static_cast<char>(character - ('a' - 'A'))
               : character;
}

[[nodiscard]] constexpr bool IsAsciiLetter(char character) noexcept
{
    const char upper = AsciiUpper(character);
    return upper >= 'A' && upper <= 'Z';
}

[[nodiscard]] constexpr bool IsAsciiDigit(char character) noexcept
{
    return character >= '0' && character <= '9';
}

[[nodiscard]] inline bool StartsWithIgnoreCase(const char* text,
                                               std::size_t textLength,
                                               const char* prefix) noexcept
{
    std::size_t length = 0;
    while(prefix[length] != '\0')
    {
        if(length >= textLength || AsciiUpper(text[length]) != AsciiUpper(prefix[length]))
        {
            return false;
        }
        ++length;
    }
    return true;
}

[[nodiscard]] inline GuestFilePathTranslation TranslateGuestFilePath(
    const char* input, char* output, std::size_t outputCapacity) noexcept
{
    GuestFilePathTranslation result;
    if(input == nullptr || output == nullptr || outputCapacity == 0)
    {
        return result;
    }

    output[0] = '\0';
    std::size_t inputLength = 0;
    while(input[inputLength] != '\0')
    {
        if(inputLength >= GuestFilePathCapacity - 1)
        {
            return result;
        }
        ++inputLength;
    }

    const char* rest = input;
    std::size_t restLength = inputLength;
    if(restLength >= 4 && rest[0] == '\\' && rest[1] == '?' && rest[2] == '?' &&
       rest[3] == '\\')
    {
        rest += 4;
        restLength -= 4;
    }

    const char* relative = rest;
    std::size_t relativeLength = restLength;
    if(relativeLength >= 2 && IsAsciiLetter(relative[0]) && relative[1] == ':' &&
       (relativeLength == 2 || IsPathSeparator(relative[2])))
    {
        switch(AsciiUpper(relative[0]))
        {
            case 'T':
                result.root = GuestFileRoot::TData;
                break;
            case 'U':
                result.root = GuestFileRoot::UData;
                break;
            case 'N':
                result.root = GuestFileRoot::NCache;
                break;
            case 'Z':
                result.root = GuestFileRoot::ZCache;
                break;
            case 'X':
                result.root = GuestFileRoot::XCache;
                break;
            case 'Y':
                result.root = GuestFileRoot::YCache;
                break;
            default:
                result.root = GuestFileRoot::XbeDirectory;
                break;
        }
        const auto prefix = relativeLength == 2 ? 2u : 3u;
        relative += prefix;
        relativeLength -= prefix;
    }
    else
    {
        constexpr char kPartitionPrefix[] = "\\Device\\Harddisk0\\Partition";
        constexpr std::size_t kPartitionPrefixLength = sizeof(kPartitionPrefix) - 1;
        if(restLength >= kPartitionPrefixLength + 1 &&
           StartsWithIgnoreCase(rest, restLength, kPartitionPrefix) &&
           IsAsciiDigit(rest[kPartitionPrefixLength]) &&
           (restLength == kPartitionPrefixLength + 1 || IsPathSeparator(rest[kPartitionPrefixLength + 1])))
        {
            const char partition = rest[kPartitionPrefixLength];
            std::size_t offset = kPartitionPrefixLength + 1;
            while(offset < restLength && IsPathSeparator(rest[offset]))
            {
                ++offset;
            }
            relative = rest + offset;
            relativeLength = restLength - offset;
            const bool cachePath =
                partition == '1' && relativeLength >= sizeof("CACHE\\") - 1 &&
                StartsWithIgnoreCase(relative, relativeLength, "CACHE") &&
                IsPathSeparator(relative[sizeof("CACHE") - 1]);
            result.root = GuestFileRoot::XbeDirectory;
            if(partition == '1')
            {
                result.root = cachePath ? GuestFileRoot::Partition5 : GuestFileRoot::UserPartition;
            }
            else if(partition == '2')
            {
                result.root = GuestFileRoot::SystemPartition;
            }
            else if(partition >= '3' && partition <= '5')
            {
                constexpr GuestFileRoot caches[]{ GuestFileRoot::XCache, GuestFileRoot::YCache,
                                                  GuestFileRoot::Partition5 };
                result.root = caches[partition - '3'];
            }
            result.is_partition_root = relativeLength == 0;
        }
        else
        {
            if(relativeLength != 0 && IsPathSeparator(relative[0]))
            {
                return result;
            }
            result.root = GuestFileRoot::None;
        }
    }

    if(relativeLength != 0 && IsPathSeparator(relative[0]))
    {
        return result;
    }

    const bool hadTrailingSeparator =
        relativeLength >= 2 && IsPathSeparator(relative[relativeLength - 1]);

    std::size_t componentStarts[GuestFilePathMaxComponents] = {};
    std::size_t componentCount = 0;
    std::size_t outLength = 0;
    std::size_t index = 0;
    bool wildcard = false;
    while(index < relativeLength)
    {
        while(index < relativeLength && IsPathSeparator(relative[index]))
        {
            ++index;
        }
        if(index >= relativeLength)
        {
            break;
        }

        const std::size_t start = index;
        while(index < relativeLength && !IsPathSeparator(relative[index]))
        {
            ++index;
        }
        const std::size_t componentLength = index - start;
        bool componentWildcard = false;
        for(std::size_t i = 0; i < componentLength; ++i)
        {
            const char character = relative[start + i];
            if(character == ':' || character == '\0')
            {
                return result;
            }
            if(character == '*' || character == '?')
            {
                componentWildcard = true;
            }
        }

        if(componentWildcard)
        {
            wildcard = true;
            break;
        }

        if(componentLength == 1 && relative[start] == '.')
        {
            continue;
        }
        if(componentLength == 2 && relative[start] == '.' &&
           relative[start + 1] == '.')
        {
            if(componentCount == 0)
            {
                return result;
            }
            --componentCount;
            outLength = componentStarts[componentCount];
            output[outLength] = '\0';
            continue;
        }

        if(componentCount >= GuestFilePathMaxComponents)
        {
            return result;
        }
        const std::size_t separatorLength = outLength != 0 ? 1 : 0;
        if(outLength + separatorLength + componentLength >= outputCapacity)
        {
            return result;
        }
        componentStarts[componentCount++] = outLength;
        if(separatorLength != 0)
        {
            output[outLength++] = '\\';
        }
        for(std::size_t i = 0; i < componentLength; ++i)
        {
            output[outLength++] = relative[start + i];
        }
        output[outLength] = '\0';
    }

    result.wildcard_truncated = wildcard;
    result.trailing_separator = wildcard ? false : hadTrailingSeparator;
    result.valid = true;
    return result;
}

// The native XAPI uses both "\??\x:" and "x:\". Normalize just the drive
// letter, leaving path components for the bounded translator above.
[[nodiscard]] inline char GuestDriveLetter(const char* name) noexcept
{
    if(!name)
    {
        return 0;
    }
    if(std::strncmp(name, "\\??\\", 4) == 0)
    {
        name += 4;
    }
    if(IsAsciiLetter(name[0]) && name[1] == ':' && (!name[2] || IsPathSeparator(name[2])))
    {
        return AsciiUpper(name[0]);
    }
    return 0;
}

// Normalize the drive-relative suffix before appending it to a mount. This
// prevents ".." from escaping a subdirectory link such as T:.
[[nodiscard]] inline bool ApplyDriveTarget(const char* target, GuestFilePathTranslation& translation,
                                           char* relative, std::size_t capacity) noexcept
{
    char prefix[GuestFilePathCapacity]{};
    constexpr char cdrom[] = "\\Device\\CdRom0";
    if(std::strlen(target) == sizeof(cdrom) - 1 &&
       StartsWithIgnoreCase(target, sizeof(cdrom) - 1, cdrom))
    {
        translation.root = GuestFileRoot::XbeDirectory;
        return true;
    }
    const auto mount = TranslateGuestFilePath(target, prefix, sizeof(prefix));
    if(!mount.valid || mount.wildcard_truncated || mount.root == GuestFileRoot::None ||
       mount.root == GuestFileRoot::XbeDirectory ||
       !StartsWithIgnoreCase(target, std::strlen(target), "\\Device\\Harddisk0\\Partition"))
    {
        return false;
    }
    const auto length = std::strlen(relative);
    auto prefixLength = std::strlen(prefix);
    if(prefixLength && length)
    {
        prefix[prefixLength++] = '\\';
    }
    if(prefixLength + length >= capacity)
    {
        return false;
    }
    std::memmove(relative + prefixLength, relative, length + 1);
    std::memcpy(relative, prefix, prefixLength);
    translation.root = mount.root;
    if(mount.root == GuestFileRoot::UserPartition &&
       StartsWithIgnoreCase(relative, prefixLength + length, "CACHE\\"))
    {
        translation.root = GuestFileRoot::Partition5;
    }
    return true;
}

} // namespace cxbx::kernel
