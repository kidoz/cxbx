// SPDX-License-Identifier: MIT
#include "guest_files.h"
#include "guest_file_path.h"

#include <algorithm>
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

GuestFiles::GuestFiles(const fs::path& title, const fs::path& data, std::uint32_t titleId, std::uint32_t version)
    : titleDirectory(title)
{
    fs::create_directories(data);
    if(const auto* failure = drives.Prepare(data, {}, titleId, version))
    {
        throw std::runtime_error(failure);
    }
}

IoResult GuestFiles::Open(const char* name, std::uint32_t access, std::uint32_t disposition, std::uint32_t& handle)
{
    char relative[kernel::GuestFilePathCapacity]{};
    const auto path = kernel::TranslateGuestFilePath(name, relative, sizeof(relative));
    if(!path.valid || path.trailing_separator || path.wildcard_truncated || !*relative || disposition > 5)
    {
        return { InvalidParameter };
    }
    fs::path target;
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
        default: return { InvalidParameter };
    }
    const bool writable = (access & 0x50000002u) != 0;
    if((!writable && disposition != 1) ||
       ((path.root == Root::XbeDirectory || path.root == Root::SystemPartition) && writable))
    {
        return { AccessDenied };
    }
    std::replace(std::begin(relative), std::end(relative), '\\', '/');
    std::error_code error;
    for(const auto& part : fs::path(relative))
    {
        auto candidate = target / part;
        // FATX names are case insensitive, including on Linux.
        if(!fs::exists(candidate, error))
        {
            fs::directory_iterator entries(target, error);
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
                return { NotFound };
            }
        }
        if(fs::is_symlink(candidate, error))
        {
            return { AccessDenied };
        }
        target = candidate;
    }
    const bool exists = fs::exists(target, error);
    if(error || (exists && !fs::is_regular_file(target, error)))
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
    file->readable = (access & 0x90000001u) != 0;
    file->writable = writable;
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

std::uint32_t GuestFiles::Close(std::uint32_t handle)
{
    return handles.Remove(handle).resource ? 0 : InvalidHandle;
}

std::uint32_t GuestFiles::Duplicate(std::uint32_t handle, bool closeSource)
{
    return handles.Duplicate(handle, closeSource);
}
} // namespace cxbx::portable
