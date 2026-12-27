// SPDX-License-Identifier: MIT
#include "guest_files.h"
#include "guest_file_path.h"
#include "guest_file_transfer.h"
#include <string_view>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>

namespace cxbx::portable
{
namespace fs = std::filesystem;
namespace
{
constexpr std::uint32_t InvalidHandle = 0xc0000008;
constexpr std::uint32_t InvalidParameter = 0xc000000d;
constexpr std::uint32_t AccessDenied = 0xc0000022;
constexpr std::uint32_t NotFound = 0xc0000034;
constexpr std::uint32_t Collision = 0xc0000035;
constexpr std::uint32_t EndOfFile = 0xc0000011;
constexpr std::uint32_t IoError = 0xc0000185;

bool SameName(const std::string& left, const std::string& right)
{
    return left.size() == right.size() && kernel::StartsWithIgnoreCase(left.c_str(), left.size(), right.c_str());
}
} // namespace

GuestFiles::GuestFiles(const fs::path& title, const fs::path& data, std::uint32_t titleId, std::uint32_t version, bool overlay)
    : titleDirectory(title)
{
    fs::create_directories(data);
    links.emplace('D', "\\Device\\CdRom0");
    if(overlay)
    {
        overlayDirectory = data / "D";
        if(fs::is_symlink(fs::symlink_status(overlayDirectory)))
        {
            throw std::runtime_error("Invalid title overlay");
        }
        fs::create_directories(overlayDirectory);
        if(fs::equivalent(titleDirectory, overlayDirectory))
        {
            throw std::runtime_error("Overlay must be separate from title directory");
        }
    }
    if(const auto* failure = drives.Prepare(data, {}, titleId, version))
    {
        throw std::runtime_error(failure);
    }
}

namespace
{
char LinkLetter(const std::string& name)
{
    if(name.size() != 2 && !(name.size() == 6 && name.starts_with("\\??\\")))
    {
        return 0;
    }
    return kernel::GuestDriveLetter(name.c_str());
}
} // namespace
std::uint32_t GuestFiles::Link(const std::string& name, const std::string* target)
{
    const char letter = LinkLetter(name);
    if(!letter)
    {
        return InvalidParameter;
    }
    if(!target)
    {
        return links.erase(letter) ? 0 : NotFound;
    }
    auto path = *target;
    while(!path.empty() && kernel::IsPathSeparator(path.back()))
    {
        path.pop_back();
    }
    char relative[kernel::GuestFilePathCapacity]{};
    kernel::GuestFilePathTranslation translation{};
    if(!kernel::ApplyDriveTarget(path.c_str(), translation, relative, sizeof(relative)))
    {
        return InvalidParameter;
    }
    return links.emplace(letter, path).second ? 0 : Collision;
}

std::uint32_t GuestFiles::OpenObject(const std::string& name, bool directory, std::uint32_t& handle)
{
    if(directory ? name != "\\??" && name != "\\??\\" : !links.contains(LinkLetter(name)))
    {
        return NotFound;
    }
    auto file = std::make_shared<File>();
    file->directory = directory;
    if(!directory)
    {
        file->target = links.at(LinkLetter(name));
    }
    handle = handles.Insert({ file });
    return handle ? 0 : 0xc000009au;
}

std::uint32_t GuestFiles::NextLink(std::uint32_t handle, std::uint32_t index, char& letter) const
{
    const auto file = handles.Pin(handle);
    if(!file || !file->directory || !file->path.empty())
    {
        return InvalidHandle;
    }
    if(index >= links.size())
    {
        return 0x8000001a;
    }
    letter = std::next(links.begin(), static_cast<std::ptrdiff_t>(index))->first;
    return 0;
}

std::uint32_t GuestFiles::Resolve(const char* name, bool writable, fs::path& target, bool allowRoot) const
{
    char relative[kernel::GuestFilePathCapacity]{};
    auto path = kernel::TranslateGuestFilePath(name, relative, sizeof(relative));
    if(!path.valid || path.wildcard_truncated || (!allowRoot && (path.trailing_separator || !*relative)))
    {
        return InvalidParameter;
    }
    const char letter = kernel::GuestDriveLetter(name);
    if(const auto link = links.find(letter); link != links.end())
    {
        if(!kernel::ApplyDriveTarget(link->second.c_str(), path, relative, sizeof(relative)))
        {
            return InvalidParameter;
        }
    }
    else if(letter && path.root == kernel::GuestFileRoot::XbeDirectory)
    {
        return NotFound;
    }
    using Root = kernel::GuestFileRoot;
    switch(path.root)
    {
        case Root::TData: target = drives.t; break;
        case Root::UData: target = drives.u; break;
        case Root::ZCache: target = drives.z; break;
        case Root::XCache: target = drives.x; break;
        case Root::YCache: target = drives.y; break;
        case Root::UserPartition: target = drives.user; break;
        case Root::XbeDirectory:
        case Root::SystemPartition: target = titleDirectory; break;
        default: return InvalidParameter;
    }
    const bool overlay = path.root == Root::XbeDirectory && letter && !overlayDirectory.empty();
    if(writable && (path.root == Root::SystemPartition || (path.root == Root::XbeDirectory && !overlay)))
    {
        return AccessDenied;
    }
    std::replace(std::begin(relative), std::end(relative), '\\', '/');
    std::error_code error;
    const auto locate = [&](fs::path& base) -> std::uint32_t
    {
        for(const auto& part : fs::path(relative))
        {
            auto candidate = base / part;
            // FATX names are case insensitive, including on Linux.
            if(!fs::exists(candidate, error))
            {
                fs::directory_iterator entries(base, error);
                for(; !error && entries != fs::directory_iterator{}; entries.increment(error))
                {
                    if(SameName(entries->path().filename().string(), part.string()))
                    {
                        candidate = entries->path();
                        break;
                    }
                }
                if(error)
                {
                    return NotFound;
                }
            }
            if(fs::is_symlink(candidate, error))
            {
                return AccessDenied;
            }
            base = candidate;
        }
        return 0;
    };
    if(overlay)
    {
        auto shadow = overlayDirectory;
        const auto status = locate(shadow);
        if(status && status != NotFound)
        {
            return status;
        }
        if(!status && fs::exists(shadow, error))
        {
            target = shadow;
            return 0;
        }
        if(writable)
        {
            if(status)
            {
                return status;
            }
            const auto source = locate(target);
            if(source && source != NotFound)
            {
                return source;
            }
            if(!source && fs::is_regular_file(target, error) && !fs::copy_file(target, shadow, error))
            {
                return AccessDenied;
            }
            target = shadow;
            return 0;
        }
    }
    return locate(target);
}

IoResult GuestFiles::Open(const char* name, std::uint32_t access, std::uint32_t disposition, std::uint32_t& handle, std::uint32_t options)
{
    const bool writable = (access & 0x50000002u) != 0;
    if(disposition > 5)
    {
        return { InvalidParameter };
    }
    const std::string_view path{ name ? name : "" };
    options = kernel::FileOptions(options, path.ends_with('\\') || path.ends_with('/'));
    const bool directory = (options & 1u) != 0;
    const bool removable = (access & 0x10000u) != 0;
    if(!writable && !directory && disposition != 1)
    {
        return { AccessDenied };
    }
    fs::path target;
    if(directory && !removable && !writable && disposition == 1 &&
       (SameName(name, "\\Device\\CdRom0") || SameName(name, "\\Device\\CdRom0\\") || SameName(name, "D:\\")))
    {
        target = titleDirectory;
    }
    else if(const auto status = Resolve(name, writable || removable || disposition != 1, target, directory && !removable && !writable && disposition == 1))
    {
        return { status };
    }
    std::error_code error;
    const bool exists = fs::exists(target, error);
    if(error || (exists && !(directory ? fs::is_directory(target, error) : fs::is_regular_file(target, error))))
    {
        return { AccessDenied };
    }
    if(!exists && (disposition == 1 || disposition == 4))
    {
        return { NotFound };
    }
    if(exists && disposition == 2)
    {
        return { Collision };
    }
    const bool truncate = disposition == 0 || disposition == 4 || disposition == 5;
    auto file = std::make_shared<File>();
    file->path = target;
    file->removable = removable;
    if(directory)
    {
        if(!exists && !fs::create_directory(target, error))
        {
            return { AccessDenied };
        }
        file->directory = true;
        handle = handles.Insert({ file });
        return handle ? IoResult{ 0, exists ? 1u : 2u } : IoResult{ 0xc000009au };
    }
    file->asynchronous = !kernel::SynchronousFile(options);
    file->readable = (access & 0x90000001u) != 0;
    file->writable = writable;
    // Metadata-only opens use the path directly. On Windows an open
    // std::fstream would block deletion through an independent guest open.
    if(file->readable || file->writable)
    {
        auto mode = std::ios::binary | std::ios::in;
        if(writable)
        {
            mode |= std::ios::out;
        }
        if(truncate || !exists)
        {
            mode |= std::ios::trunc;
        }
        file->stream.open(target, mode);
        if(!file->stream)
        {
            return { AccessDenied };
        }
    }
    handle = handles.Insert({ file });
    if(!handle)
    {
        return { 0xc000009au };
    }
    // FILE_CREATED, FILE_OPENED, FILE_SUPERSEDED or FILE_OVERWRITTEN.
    return { 0, !exists ? 2u : !truncate      ? 1u
                           : disposition == 0 ? 0u
                                              : 3u };
}

IoResult GuestFiles::Transfer(std::uint32_t handle, std::span<char> buffer, bool write, std::optional<std::uint64_t> offset)
{
    const auto file = handles.Pin(handle);
    if(!file)
    {
        return { InvalidHandle };
    }
    if(write ? !file->writable : !file->readable)
    {
        return { AccessDenied };
    }
    auto& stream = file->stream;
    stream.clear();
    const auto position = offset.value_or(file->position);
    if(position > std::numeric_limits<std::streamoff>::max() || buffer.size() > UINT32_MAX)
    {
        return { InvalidParameter };
    }
    if(buffer.empty())
    {
        return {};
    }
    std::uint32_t count = static_cast<std::uint32_t>(buffer.size());
    if(write)
    {
        stream.seekp(static_cast<std::streamoff>(position));
        stream.write(buffer.data(), count);
        stream.flush();
        if(!stream)
        {
            return { IoError };
        }
    }
    else
    {
        stream.seekg(static_cast<std::streamoff>(position));
        stream.read(buffer.data(), count);
        if(stream.bad() || (stream.fail() && !stream.eof()))
        {
            return { IoError };
        }
        count = static_cast<std::uint32_t>(stream.gcount());
        if(!count)
        {
            return { EndOfFile };
        }
    }
    file->position = position + count;
    return { 0, count };
}

namespace
{
bool Matches(const std::string& mask, const std::string& name)
{
    std::size_t p = 0, i = 0, star = std::string::npos, retry = 0;
    while(i < name.size())
    {
        if(p < mask.size() && mask[p] == '*')
        {
            star = p++;
            retry = i;
        }
        else if(p < mask.size() && (mask[p] == '?' || kernel::AsciiUpper(mask[p]) == kernel::AsciiUpper(name[i])))
        {
            ++p;
            ++i;
        }
        else if(star != std::string::npos)
        {
            p = star + 1;
            i = ++retry;
        }
        else
        {
            return false;
        }
    }
    return mask.find_first_not_of('*', p) == std::string::npos;
}

constexpr std::uint32_t BadClass = 0xc0000003;
constexpr std::uint32_t TooSmall = 0xc0000004;

template <class T>
IoResult CopyInfo(std::span<char> buffer, const T& info)
{
    if(buffer.size() < sizeof(info))
    {
        return { TooSmall };
    }
    std::memcpy(buffer.data(), &info, sizeof(info));
    return { 0, sizeof(info) };
}

IoResult QueryPath(const fs::path& path, std::uint32_t type, std::span<char> buffer, bool pending = false)
{
    std::error_code error;
    const auto modified = fs::last_write_time(path, error);
    if(error)
    {
        return { NotFound };
    }
    using Ticks = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;
#if __cpp_lib_chrono >= 201907L
    const auto timestamp = std::chrono::clock_cast<std::chrono::system_clock>(modified);
#else
    const auto timestamp = fs::file_time_type::clock::to_sys(modified);
#endif
    const auto ticks = std::chrono::duration_cast<Ticks>(timestamp.time_since_epoch()).count() + 116444736000000000LL;
    const auto time = static_cast<std::uint64_t>(ticks);
    const bool directory = fs::is_directory(path, error);
    const auto size = directory ? 0 : fs::file_size(path, error);
    if(error)
    {
        return { IoError };
    }
    const std::uint64_t allocation = (size + 4095) & ~std::uint64_t(4095);
    const std::uint64_t attributes = directory ? 16 : 128;
    switch(type)
    {
        case 4: return CopyInfo(buffer, std::array{ time, time, time, time, attributes });
        case 5: return CopyInfo(buffer, std::array<std::uint64_t, 3>{ allocation, size, 1ull | (std::uint64_t(pending) << 32u) | (std::uint64_t(directory) << 40u) });
        case 34: return CopyInfo(buffer, std::array<std::uint64_t, 7>{ time, time, time, time, allocation, size, attributes });
        default: return { BadClass };
    }
}
} // namespace

IoResult GuestFiles::Directory(std::uint32_t handle, std::span<char> buffer, const std::string& mask, bool restart)
{
    const auto file = handles.Pin(handle);
    if(!file || !file->directory || file->path.empty())
    {
        return { InvalidHandle };
    }
    std::error_code error;
    if(restart || !file->cursor)
    {
        file->mask = mask.empty() ? "*" : mask;
        file->cursor.emplace(file->path, error);
        if(error)
        {
            return { AccessDenied };
        }
    }
    auto& cursor = *file->cursor;
    while(cursor != fs::directory_iterator{})
    {
        const auto name = cursor->path().filename().string();
        if(Matches(file->mask, name) && !cursor->is_symlink(error) && !error)
        {
            // FILE_DIRECTORY_INFORMATION has a 64-byte prefix and no
            // terminator. A failed short read must leave the row pending.
            const auto count = 64 + name.size();
            if(buffer.size() < count)
            {
                return { 0xc0000023 };
            }
            std::array<char, 56> info{};
            if(const auto result = QueryPath(cursor->path(), 34, info); result.status)
            {
                return result;
            }
            std::fill_n(buffer.data(), 8, 0);
            std::memcpy(buffer.data() + 8, info.data(), 32);
            std::memcpy(buffer.data() + 40, info.data() + 40, 8);
            std::memcpy(buffer.data() + 48, info.data() + 32, 8);
            std::memcpy(buffer.data() + 56, info.data() + 48, 4);
            const auto length = static_cast<std::uint32_t>(name.size());
            std::memcpy(buffer.data() + 60, &length, 4);
            std::memcpy(buffer.data() + 64, name.data(), length);
            cursor.increment(error);
            return { 0, static_cast<std::uint32_t>(count) };
        }
        cursor.increment(error);
        if(error)
        {
            return { IoError };
        }
    }
    return { 0x80000006 }; // STATUS_NO_MORE_FILES
}

IoResult GuestFiles::Attributes(const char* name, std::span<char> buffer)
{
    fs::path target;
    if(const auto status = Resolve(name, false, target))
    {
        return { status };
    }
    return QueryPath(target, 34, buffer);
}

IoResult GuestFiles::Information(std::uint32_t handle, std::uint32_t type, std::span<char> buffer, bool set, bool volume)
{
    const auto file = handles.Pin(handle);
    if(!file || file->path.empty())
    {
        return { InvalidHandle };
    }
    std::error_code error;
    if(volume)
    {
        if(type == 4)
        {
            return CopyInfo(buffer, std::array{ 7u, 0u });
        }
        if(type == 5)
        {
            return CopyInfo(buffer, std::array{ 2u, 42u, 4u, 0x58544146u }); // FATX
        }
        if(type != 3)
        {
            return { BadClass };
        }
        const auto space = fs::space(file->path, error);
        if(error)
        {
            return { IoError };
        }
        return CopyInfo(buffer, std::array<std::uint64_t, 3>{ space.capacity / 16384, space.available / 16384, 32ull | (512ull << 32u) });
    }
    if(!set)
    {
        return type == 14 ? CopyInfo(buffer, file->position) : QueryPath(file->path, type, buffer, file->deletePending);
    }
    if(type == 13)
    {
        if(!file->removable || buffer.empty())
        {
            return { AccessDenied };
        }
        file->deletePending = buffer[0] != 0;
        return {};
    }
    if(type != 14 && type != 19 && type != 20)
    {
        return { BadClass };
    }
    std::int64_t value{};
    if(buffer.size() < sizeof(value))
    {
        return { TooSmall };
    }
    std::memcpy(&value, buffer.data(), sizeof(value));
    if(value < 0)
    {
        return { InvalidParameter };
    }
    const auto size = static_cast<std::uint64_t>(value);
    if(type == 14)
    {
        file->position = size;
        return {};
    }
    if(!file->writable)
    {
        return { AccessDenied };
    }
    if(type == 20 || fs::file_size(file->path, error) > size)
    {
        fs::resize_file(file->path, size, error);
    }
    return { error ? IoError : 0 };
}

std::optional<std::string> GuestFiles::LinkTarget(std::uint32_t handle) const
{
    const auto file = handles.Pin(handle);
    if(!file || file->target.empty())
    {
        return {};
    }
    return file->target;
}

IoResult GuestFiles::Flush(std::uint32_t handle)
{
    const auto file = handles.Pin(handle);
    if(!file || file->directory || !file->target.empty())
    {
        return { InvalidHandle };
    }
    if(!file->writable)
    {
        return { AccessDenied };
    }
    file->stream.clear();
    file->stream.flush();
    return { file->stream ? 0u : IoError };
}

IoResult GuestFiles::Control(std::uint32_t handle, std::uint32_t code, std::span<char> buffer)
{
    const auto file = handles.Pin(handle);
    if(!file || file->path.empty())
    {
        return { InvalidHandle };
    }
    switch(code)
    {
        case 0x90028: return {}; // FSCTL_IS_VOLUME_MOUNTED
        case 0x70000:            // IOCTL_DISK_GET_DRIVE_GEOMETRY
        {
            std::error_code error;
            const auto space = fs::space(file->path, error);
            if(error)
            {
                return { IoError };
            }
            constexpr std::uint64_t cylinder = 512ull * 63 * 16;
            return CopyInfo(buffer, std::array<std::uint64_t, 3>{ space.capacity / cylinder, 12ull | (16ull << 32u), 63ull | (512ull << 32u) });
        }
        default: return { 0xc0000010 }; // STATUS_INVALID_DEVICE_REQUEST
    }
}

std::uint32_t GuestFiles::Close(std::uint32_t handle)
{
    const auto file = handles.Remove(handle).resource;
    if(!file)
    {
        return InvalidHandle;
    }
    if(file.use_count() == 1 && file->deletePending)
    {
        if(file->stream.is_open())
        {
            file->stream.close();
        }
        std::error_code error;
        if(!fs::remove(file->path, error))
        {
            return AccessDenied;
        }
    }
    return 0;
}

std::uint32_t GuestFiles::Duplicate(std::uint32_t handle, bool closeSource)
{
    return handles.Duplicate(handle, closeSource);
}
} // namespace cxbx::portable
