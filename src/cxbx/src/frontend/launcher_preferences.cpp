// SPDX-License-Identifier: MIT
#include "launcher_preferences.h"
#include "launch_files.h"

#include <cstdlib>
#include <memory>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <stdexcept>
#include <utility>

namespace cxbx::frontend
{
namespace fs = std::filesystem;
namespace
{
constexpr auto MaxEntries = 10u;
constexpr auto MaxBytes = 64u * 1024u;

bool Valid(const launcher_preferences& value)
{
    const auto validMode = [](int mode)
    { return mode >= 0 && mode <= 2; };
    return validMode(value.generation) && validMode(value.launcher_debug) && validMode(value.kernel_debug) &&
           value.recent_xbe.size() <= MaxEntries && value.recent_exe.size() <= MaxEntries;
}
} // namespace

fs::path PreferencesFile()
{
#ifdef _WIN32
    const auto directory = [](const char* name)
    {
        char* value = nullptr;
        if(_dupenv_s(&value, nullptr, name) != 0 || !value)
        {
            return fs::path{};
        }
        const std::unique_ptr<char, decltype(&std::free)> owner(value, std::free);
        return fs::path(owner.get());
    };
    if(auto custom = directory("CXBX_CONFIG_DIR"); !custom.empty())
    {
        return custom / "launcher.conf";
    }
    if(auto appData = directory("APPDATA"); !appData.empty())
    {
        return appData / "cxbx/launcher.conf";
    }
#else
    if(const auto* directory = std::getenv("CXBX_CONFIG_DIR"); directory && *directory)
    {
        return fs::path(directory) / "launcher.conf";
    }
    if(const auto* config = std::getenv("XDG_CONFIG_HOME"); config && fs::path(config).is_absolute())
    {
        return fs::path(config) / "cxbx/launcher.conf";
    }
    if(const auto* home = std::getenv("HOME"); home && *home)
    {
        return fs::path(home) / ".config/cxbx/launcher.conf";
    }
#endif
    return {};
}

bool ReadPreferences(const fs::path& file, launcher_preferences& preferences)
{
    std::error_code error;
    if(file.empty() || !fs::is_regular_file(file, error) || fs::file_size(file, error) > MaxBytes)
    {
        return false;
    }
    std::ifstream input(file, std::ios::binary);
    launcher_preferences next;
    std::string version;
    if(!(input >> version) || version != "cxbx-launcher-v1" ||
       !(input >> next.generation >> next.trust_warning_seen >> next.launcher_debug >> next.kernel_debug >>
         std::quoted(next.launcher_log) >> std::quoted(next.kernel_log)))
    {
        return false;
    }
    for(auto* entries : { &next.recent_xbe, &next.recent_exe })
    {
        unsigned count = 0;
        if(!(input >> count) || count > MaxEntries)
        {
            return false;
        }
        entries->resize(count);
        for(auto& path : *entries)
        {
            if(!(input >> std::quoted(path)) || path.empty())
            {
                return false;
            }
        }
    }
    input >> std::ws;
    if(!input.eof() || !Valid(next))
    {
        return false;
    }
    preferences = std::move(next);
    return true;
}

void WritePreferences(const fs::path& file, const launcher_preferences& preferences)
{
    if(file.empty() || !Valid(preferences))
    {
        throw std::runtime_error("Invalid launcher preferences or configuration directory.");
    }
    std::ostringstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "cxbx-launcher-v1\n"
           << preferences.generation << ' ' << preferences.trust_warning_seen << ' '
           << preferences.launcher_debug << ' ' << preferences.kernel_debug << '\n'
           << std::quoted(preferences.launcher_log) << '\n'
           << std::quoted(preferences.kernel_log) << '\n';
    for(const auto* entries : { &preferences.recent_xbe, &preferences.recent_exe })
    {
        output << entries->size() << '\n';
        for(const auto& path : *entries)
        {
            output << std::quoted(path) << '\n';
        }
    }
    WriteConfig(file, output.str());
}

void WriteConfig(const fs::path& file, std::string_view contents)
{
    const auto root = file.parent_path();
    fs::create_directories(root);
    // Each writer owns a separate staging directory on the same filesystem.
    const auto directory = CreateLaunchDirectory(root, 0);
    const auto pending = directory / "launcher.tmp";
    std::error_code error;
    try
    {
        std::ofstream output(pending, std::ios::binary);
        output << contents;
        output.close();
        if(!output || fs::file_size(pending) > MaxBytes)
        {
            throw std::runtime_error("Could not save launcher preferences.");
        }
        fs::rename(pending, file);
    }
    catch(...)
    {
        fs::remove(pending, error);
        fs::remove(directory, error);
        throw;
    }
    fs::remove(directory, error);
}
} // namespace cxbx::frontend
