// SPDX-License-Identifier: MIT
#include "device_preferences.h"
#include "launcher_preferences.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace cxbx::frontend
{
namespace fs = std::filesystem;
namespace
{
template <std::size_t N>
bool ReadString(std::istream& input, char (&destination)[N])
{
    std::string value;
    if(!(input >> std::quoted(value)) || value.size() >= N || value.find('\0') != std::string::npos)
    {
        return false;
    }
    std::memcpy(destination, value.c_str(), value.size() + 1);
    return true;
}

bool Valid(const DeviceSettings& settings)
{
    const auto& video = settings.video;
    if(!video.m_szVideoResolution[0] || !std::memchr(video.m_szVideoResolution, 0, sizeof(video.m_szVideoResolution)) ||
       (video.m_bFullscreen != 0 && video.m_bFullscreen != 1) || (video.m_bVSync != 0 && video.m_bVSync != 1))
    {
        return false;
    }
    for(const auto& name : settings.controller.m_DeviceName)
    {
        if(!std::memchr(name, 0, sizeof(name)))
        {
            return false;
        }
    }
    for(const auto& mapping : settings.controller.m_ObjectConfig)
    {
        if(mapping.dwDevice != -1 &&
           (!ValidMapping(mapping) || !settings.controller.m_DeviceName[mapping.dwDevice][0]))
        {
            return false;
        }
    }
    return true;
}
} // namespace

fs::path DevicePreferencesFile()
{
    auto path = PreferencesFile();
    if(!path.empty())
    {
        path.replace_filename("devices.conf");
    }
    return path;
}

bool ReadDevicePreferences(const fs::path& file, DeviceSettings& settings)
{
    std::error_code error;
    if(file.empty() || !fs::is_regular_file(file, error) || fs::file_size(file, error) > 65536)
    {
        return false;
    }
    DeviceSettings next;
    auto& video = next.video;
    std::ifstream input(file, std::ios::binary);
    std::string version;
    if(!(input >> version) || version != "cxbx-devices-v1" ||
       !(input >> video.m_dwDisplayAdapter >> video.m_dwDirect3DDevice >> video.m_bFullscreen >> video.m_bVSync) ||
       !ReadString(input, video.m_szVideoResolution))
    {
        return false;
    }
    for(auto& name : next.controller.m_DeviceName)
    {
        if(!ReadString(input, name))
        {
            return false;
        }
    }
    for(auto& mapping : next.controller.m_ObjectConfig)
    {
        if(!(input >> mapping.dwDevice >> mapping.dwInfo >> mapping.dwFlags))
        {
            return false;
        }
    }
    input >> std::ws;
    if(!input.eof() || !Valid(next))
    {
        return false;
    }
    settings = next;
    return true;
}

void WriteDevicePreferences(const fs::path& file, const DeviceSettings& settings)
{
    if(file.empty() || !Valid(settings))
    {
        throw std::runtime_error("Invalid device preferences");
    }
    const auto& video = settings.video;
    std::ostringstream output;
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output << "cxbx-devices-v1\n"
           << video.m_dwDisplayAdapter << ' ' << video.m_dwDirect3DDevice << ' '
           << video.m_bFullscreen << ' ' << video.m_bVSync << '\n'
           << std::quoted(video.m_szVideoResolution) << '\n';
    for(const auto& name : settings.controller.m_DeviceName)
    {
        output << std::quoted(name) << '\n';
    }
    for(const auto& mapping : settings.controller.m_ObjectConfig)
    {
        output << mapping.dwDevice << ' ' << mapping.dwInfo << ' ' << mapping.dwFlags << '\n';
    }
    WriteConfig(file, output.str());
}
} // namespace cxbx::frontend
