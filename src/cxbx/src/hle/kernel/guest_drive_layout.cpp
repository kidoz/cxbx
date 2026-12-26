// SPDX-License-Identifier: MIT
#include "guest_drive_layout.h"
#include "guest_file_path.h"

#include <cstdio>
#include <cstring>
#include <utility>

namespace cxbx::kernel
{
namespace fs = std::filesystem;
namespace
{
bool EnsureDirectory(const fs::path& path)
{
    std::error_code error;
    return fs::create_directory(path, error) || (!error && fs::is_directory(path, error));
}

std::string HexId(std::uint32_t id)
{
    char text[9]{};
    std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned>(id));
    return text;
}
} // namespace

const char* GuestDriveLayout::Prepare(const fs::path& dataRoot, const fs::path& systemRoot,
                                      std::uint32_t titleId, std::uint32_t version)
{
    GuestDriveLayout next;
    constexpr auto partitionError = "Could not map Xbox hard disk partitions";
    next.user = dataRoot / "CxbxPartition1";
    if(dataRoot.empty() || !EnsureDirectory(next.user))
    {
        return partitionError;
    }
    if(!systemRoot.empty())
    {
        std::error_code error;
        if(!fs::is_directory(systemRoot, error))
        {
            return partitionError;
        }
        next.system = systemRoot;
        const auto installed = "xboxdashdata." + HexId(version);
        if(!fs::exists(systemRoot / installed, error) && !error &&
           fs::is_directory(systemRoot / "XDASHDATA", error))
        {
            next.dashboardDataName = installed;
            next.recovery = fs::is_directory(systemRoot / "XDASH", error);
        }
    }

    const auto title = HexId(titleId);
    struct Mount
    {
        const char* folder;
        fs::path& path;
        const char* failure;
    };
    const Mount mounts[] = {
        { "TDATA", next.t, "Could not map T:" },
        { "UDATA", next.u, "Could not map U:" },
        { "CxbxCache", next.z, "Could not map Z:" },
        { "CxbxCacheX", next.x, "Could not map X:" },
        { "CxbxCacheY", next.y, "Could not map Y:" },
    };
    for(const auto& mount : mounts)
    {
        const auto parent = dataRoot / mount.folder;
        mount.path = parent / title;
        if(!EnsureDirectory(parent) || !EnsureDirectory(mount.path))
        {
            return mount.failure;
        }
    }
    if(!EnsureDirectory(next.z / "CACHE"))
    {
        return "Could not map Z:";
    }
    *this = std::move(next);
    return nullptr;
}

bool GuestDriveLayout::ResolveSystemDirectory(char* relative, std::size_t capacity) const
{
    if(!relative || !std::memchr(relative, 0, capacity))
    {
        return false;
    }
    const auto length = dashboardDataName.size();
    if(length && StartsWithIgnoreCase(relative, std::strlen(relative), dashboardDataName.c_str()) &&
       (relative[length] == '\\' || relative[length] == '\0'))
    {
        constexpr char directory[] = "XDASHDATA";
        std::memmove(relative + sizeof(directory) - 1, relative + length, std::strlen(relative + length) + 1);
        std::memcpy(relative, directory, sizeof(directory) - 1);
    }
    else if(recovery && *relative &&
            !(StartsWithIgnoreCase(relative, std::strlen(relative), "XODASH") && (!relative[6] || relative[6] == '\\')))
    {
        // Recovery media splits partition 2 across three sibling folders.
        constexpr char prefix[] = "XDASH\\";
        const auto size = std::strlen(relative) + 1;
        if(size + sizeof(prefix) - 1 > capacity)
        {
            return false;
        }
        std::memmove(relative + sizeof(prefix) - 1, relative, size);
        std::memcpy(relative, prefix, sizeof(prefix) - 1);
    }
    return true;
}

} // namespace cxbx::kernel
