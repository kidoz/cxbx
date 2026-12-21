#include "disc_image.h"
#include "atomic_output.h"
#include "xiso.h"

#include <windows.h>
#include <winioctl.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace cxbx::platform
{
namespace fs = std::filesystem;
namespace
{
struct less_name
{
    bool operator()(const std::wstring& left, const std::wstring& right) const
    {
        return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

struct entry
{
    std::uint64_t offset;
    std::uint32_t size;
    bool directory;
    bool ready = false;
    bool listed = false;
    bool placeholder = false;
};

fs::path private_directory()
{
    const auto temp = fs::canonical(fs::temp_directory_path());
    for(unsigned attempt = 0; attempt < 64; ++attempt)
    {
        const auto dir = temp / ("cxbx-disc-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(attempt));
        if(fs::create_directory(dir))
        {
            return dir;
        }
    }
    throw std::runtime_error("Could not create a temporary Xbox disc directory.");
}

// Directory enumeration needs the correct lengths without reading file contents.
// On volumes without sparse files, populate the file normally instead.
bool placeholder(const fs::path& path, std::uint32_t length)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if(file == INVALID_HANDLE_VALUE)
    {
        // A second launch of the same document may already have a placeholder
        // or cached file. Never copy a large payload just to list it again.
        if(GetLastError() == ERROR_FILE_EXISTS)
        {
            std::error_code error;
            return fs::file_size(path, error) == length && !error;
        }
        return false;
    }
    DWORD returned = 0;
    LARGE_INTEGER size{};
    size.QuadPart = length;
    const bool success = DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) && SetFilePointerEx(file, size, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    CloseHandle(file);
    if(!success)
    {
        DeleteFileW(path.c_str());
    }
    return success;
}

std::wstring handle_path(HANDLE handle)
{
    wchar_t path[1024];
    const auto size = GetFinalPathNameByHandleW(handle, path, std::size(path), FILE_NAME_NORMALIZED);
    return size && size < std::size(path) ? std::wstring(path, size) : std::wstring{};
}

std::unique_ptr<disc_image> mounted;
} // namespace

struct disc_image::impl
{
    XisoImage image;
    HANDLE lock = INVALID_HANDLE_VALUE;
    fs::path root;
    bool owner = false;
    std::map<std::wstring, entry, less_name> entries;
    std::mutex mutex;

    ~impl()
    {
        if(lock != INVALID_HANDLE_VALUE)
        {
            CloseHandle(lock);
        }
        if(owner)
        {
            try
            {
                fs::remove_all(root);
            }
            catch(const std::exception& error)
            {
                fprintf(stderr, "CXBX: could not remove temporary disc directory: %s\n", error.what());
            }
        }
    }

    void index(const std::string& source)
    {
        // Keep the bytes stable across directory lookup, conversion and child launch.
        lock = CreateFileA(source.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if(lock == INVALID_HANDLE_VALUE)
        {
            throw std::runtime_error("Could not open the Xbox disc image for reading.");
        }
        const auto result = xiso_open(source, image);
        if(!result.ok)
        {
            throw std::runtime_error(result.message);
        }
        const auto length = fs::file_size(source) - image.base_offset;
        entries.emplace(L"", entry{ 0, 0, true });
        const auto add_entry = [&](const xiso_entry& item, const std::string& path, int)
        {
            const auto offset = item.start_sector * XISO_SECTOR_SIZE;
            if(entries.size() > 262144 || path.size() >= MAX_PATH ||
               (item.file_size && (offset > length || item.file_size > length - offset)))
            {
                throw std::runtime_error("Invalid Xbox disc file extent or oversized directory tree.");
            }
            // The shared walker rejects separators, dot components and streams.
            // Reject DOS device aliases before turning a component into a host path.
            const auto name = fs::path(item.name).wstring();
            auto stem = name.substr(0, name.find(L'.'));
            stem.erase(stem.find_last_not_of(L' ') + 1);
            if(_wcsicmp(stem.c_str(), L"CON") == 0 || _wcsicmp(stem.c_str(), L"PRN") == 0 ||
               _wcsicmp(stem.c_str(), L"AUX") == 0 || _wcsicmp(stem.c_str(), L"NUL") == 0 ||
               (stem.size() == 4 && (_wcsnicmp(stem.c_str(), L"COM", 3) == 0 || _wcsnicmp(stem.c_str(), L"LPT", 3) == 0) && stem.find_first_of(L"0123456789\u00B9\u00B2\u00B3", 3) != std::wstring::npos))
            {
                throw std::runtime_error("Unsupported device name on Xbox disc.");
            }
            const auto relative = fs::path(path.substr(1)).wstring();
            if(!entries.emplace(relative, entry{ offset, item.file_size, item.is_dir() }).second)
            {
                throw std::runtime_error("Duplicate name on Xbox disc.");
            }
        };
        if(!xiso_walk(image, add_entry))
        {
            throw std::runtime_error("Invalid Xbox disc directory tree.");
        }
        const auto boot = entries.find(L"default.xbe");
        if(boot == entries.end() || boot->second.directory || !boot->second.size)
        {
            throw std::runtime_error("Xbox disc has no default.xbe in its root directory.");
        }
    }

    void populate(const std::wstring& name, entry& item, bool metadata)
    {
        if(item.ready || (metadata && item.placeholder))
        {
            return;
        }
        const auto path = root / name;
        // Only create components from the validated index. Check each parent
        // before descending, including directories created by an earlier run.
        auto parent = root;
        for(const auto& part : fs::path(name).parent_path())
        {
            parent /= part;
            fs::create_directory(parent);
            if(fs::canonical(parent) != parent)
            {
                throw std::runtime_error("Redirected Xbox disc cache directory.");
            }
        }
        if(item.directory)
        {
            fs::create_directory(path);
            if(fs::canonical(path) != path)
            {
                throw std::runtime_error("Redirected Xbox disc directory.");
            }
        }
        else
        {
            if(metadata && placeholder(path, item.size))
            {
                item.placeholder = true;
                return;
            }
            core::AtomicOutput output(path);
            if(!output.Stream())
            {
                throw std::runtime_error("Could not create a temporary Xbox disc file.");
            }
            image.seek(item.offset);
            std::vector<char> buffer((std::min)(item.size, 1024u * 1024u));
            for(std::uint32_t remaining = item.size; remaining;)
            {
                const auto bytes = (std::min)(remaining, static_cast<std::uint32_t>(buffer.size()));
                if(!xiso_read_exact(image.ifs, buffer.data(), bytes) || fwrite(buffer.data(), 1, bytes, output.Stream()) != bytes)
                {
                    throw std::runtime_error("Could not cache Xbox disc data. Check the image and temporary disk space.");
                }
                remaining -= bytes;
            }
            if(!output.Commit())
            {
                throw std::runtime_error("Could not finish caching the Xbox disc file.");
            }
        }
        item.ready = true;
    }
};

disc_image::disc_image(const std::string& source, const std::string& directory) : state_(std::make_unique<impl>())
{
    state_->index(source);
    if(directory.empty())
    {
        state_->root = private_directory();
        state_->owner = true;
        if(executable().size() >= MAX_PATH || fs::path(executable()).parent_path() != state_->root)
        {
            throw std::runtime_error("Temporary disc path cannot be used by the Xbox loader.");
        }
        prepare(L"default.xbe", disc_request::open);
    }
    else
    {
        state_->root = fs::canonical(directory);
        state_->entries.at(L"default.xbe").ready = true;
    }
}

disc_image::~disc_image() = default;

std::string disc_image::executable() const
{
    return (state_->root / "default.xbe").string();
}

void disc_image::prepare(const std::wstring& relative, disc_request request)
{
    std::lock_guard guard(state_->mutex);
    auto& entries = state_->entries;
    auto found = entries.find(relative);
    if(found == entries.end())
    {
        return; // Normal host lookup handles absent files and guest-created output.
    }
    auto& [name, item] = *found;
    if(!name.empty())
    {
        state_->populate(name, item, request == disc_request::attributes);
    }
    if(request == disc_request::list && item.directory && !item.listed)
    {
        const auto prefix = name.empty() ? name : name + L"\\";
        for(auto it = entries.lower_bound(prefix); it != entries.end() && it->first.starts_with(prefix); ++it)
        {
            if(!it->first.empty() && it->first.find(L'\\', prefix.size()) == std::wstring::npos)
            {
                state_->populate(it->first, it->second, true);
            }
        }
        item.listed = true;
    }
}

bool mount_disc(const char* source, const char* directory) noexcept
{
    try
    {
        mounted = std::make_unique<disc_image>(source, directory);
        return true;
    }
    catch(const std::exception& error)
    {
        fprintf(stderr, "CXBX: could not mount disc: %s\n", error.what());
        return false;
    }
}

bool prepare_disc_path(void* root, void* drive, const wchar_t* relative, disc_request request) noexcept
{
    if(!mounted)
    {
        return true;
    }
    try
    {
        std::wstring name;
        if(root != drive)
        {
            auto path = handle_path(root);
            auto base = handle_path(drive);
            if(base.empty() || path.size() < base.size() || _wcsnicmp(path.c_str(), base.c_str(), base.size()) != 0 ||
               (path.size() > base.size() && path[base.size()] != L'\\'))
            {
                return true; // Data and cache partitions are independent of D:.
            }
            if(path.size() > base.size())
            {
                name = path.substr(base.size() + 1);
            }
        }
        if(*relative)
        {
            if(!name.empty())
            {
                name += L'\\';
            }
            name += relative;
        }
        mounted->prepare(name, request);
        return true;
    }
    catch(const std::exception& error)
    {
        fprintf(stderr, "CXBX: Xbox disc read failed: %s\n", error.what());
        return false;
    }
}
} // namespace cxbx::platform
