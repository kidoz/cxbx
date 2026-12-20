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
    TData,
    UData,
    ZCache,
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
    if(relativeLength >= 3 && IsAsciiLetter(relative[0]) && relative[1] == ':' &&
       IsPathSeparator(relative[2]))
    {
        switch(AsciiUpper(relative[0]))
        {
            case 'T':
                result.root = GuestFileRoot::TData;
                break;
            case 'U':
                result.root = GuestFileRoot::UData;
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
        relative += 3;
        relativeLength -= 3;
    }
    else
    {
        constexpr char kPartitionPrefix[] = "\\Device\\Harddisk0\\Partition";
        constexpr std::size_t kPartitionPrefixLength = sizeof(kPartitionPrefix) - 1;
        if(restLength >= kPartitionPrefixLength + 1 &&
           StartsWithIgnoreCase(rest, restLength, kPartitionPrefix) &&
           IsAsciiDigit(rest[kPartitionPrefixLength]))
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
            result.root = cachePath ? GuestFileRoot::ZCache : GuestFileRoot::XbeDirectory;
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

} // namespace cxbx::kernel
