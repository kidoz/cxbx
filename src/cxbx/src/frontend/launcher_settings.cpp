#include "launcher_settings.h"
#include "xbox_video.h"
#include "xbox_controller.h"
#include "shared_video_config.h"
#include "shared_controller_config.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace cxbx::frontend
{
video_settings read_video_settings()
{
    XBVideo video;
    platform::GetSharedVideoConfig(video);
    return { static_cast<int>(video.GetDisplayAdapter()), video.GetVideoResolution(),
             video.GetFullscreen() != 0, video.GetVSync() != 0 };
}

void write_video_settings(const video_settings& settings)
{
    if(settings.adapter < 0 || settings.resolution.size() >= 100)
    {
        throw std::runtime_error("Invalid video settings.");
    }
    XBVideo video;
    platform::GetSharedVideoConfig(video);
    video.SetDisplayAdapter(settings.adapter);
    video.SetVideoResolution(settings.resolution.c_str());
    video.SetFullscreen(settings.fullscreen);
    video.SetVSync(settings.vsync);
    platform::SetSharedVideoConfig(video);
}

// Display enumeration through Win32. The Vulkan backend chooses its own
// device, so the adapter choice only selects which display's modes are
// listed. Adapters that mirror another one are skipped.
static std::vector<DISPLAY_DEVICEW> attached_display_adapters()
{
    std::vector<DISPLAY_DEVICEW> result;
    for(DWORD index = 0;; ++index)
    {
        DISPLAY_DEVICEW adapter{};
        adapter.cb = sizeof(adapter);
        if(!EnumDisplayDevicesW(nullptr, index, &adapter, 0))
        {
            break;
        }
        if((adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) == 0 ||
           (adapter.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) != 0)
        {
            continue;
        }
        result.push_back(adapter);
    }
    return result;
}

// The dialog layer converts these ANSI strings to UTF-8, as it did with the
// Direct3D8 adapter descriptions.
static std::string ansi(const wchar_t* text)
{
    const int length = WideCharToMultiByte(CP_ACP, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if(length <= 1)
    {
        return {};
    }
    std::string result(static_cast<std::size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_ACP, 0, text, -1, result.data(), length, nullptr, nullptr);
    return result;
}

std::vector<std::string> video_adapters()
{
    std::vector<std::string> result;
    for(const DISPLAY_DEVICEW& adapter : attached_display_adapters())
    {
        result.emplace_back(ansi(adapter.DeviceString));
    }
    return result;
}

std::vector<std::string> video_resolutions(int adapter)
{
    std::vector<std::string> result{ "Automatic (Default)" };
    const std::vector<DISPLAY_DEVICEW> adapters = attached_display_adapters();
    if(adapter < 0 || static_cast<std::size_t>(adapter) >= adapters.size())
    {
        return result;
    }
    for(DWORD index = 0;; ++index)
    {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if(!EnumDisplaySettingsW(adapters[adapter].DeviceName, index, &mode))
        {
            break;
        }
        const char* format = nullptr;
        switch(mode.dmBitsPerPel)
        {
            case 16: format = "16bit r5g6r5"; break;
            case 32: format = "32bit x8r8g8b8"; break;
            default: continue;
        }
        char text[100];
        if(mode.dmDisplayFrequency > 1)
        {
            snprintf(text, sizeof(text), "%u x %u %s (%u hz)", static_cast<unsigned>(mode.dmPelsWidth),
                     static_cast<unsigned>(mode.dmPelsHeight), format,
                     static_cast<unsigned>(mode.dmDisplayFrequency));
        }
        else
        {
            snprintf(text, sizeof(text), "%u x %u %s", static_cast<unsigned>(mode.dmPelsWidth),
                     static_cast<unsigned>(mode.dmPelsHeight), format);
        }
        if(std::find(result.begin(), result.end(), text) == result.end())
        {
            result.emplace_back(text);
        }
    }
    return result;
}

struct controller_settings::impl
{
    XBController controller;
    bool capturing = false;
};
controller_settings::controller_settings() : state_(std::make_unique<impl>())
{
    platform::GetSharedControllerConfig(state_->controller);
}
controller_settings::~controller_settings()
{
    cancel();
}
void controller_settings::begin(void* window, int object)
{
    cancel();
    if(object < 0 || object >= XBCTRL_OBJECT_COUNT || !window)
    {
        throw std::runtime_error("Select a controller input first.");
    }
    state_->controller.ClearError();
    state_->capturing = true;
    state_->controller.ConfigBegin(static_cast<HWND>(window), static_cast<XBCtrlObject>(object));
    if(state_->controller.GetError())
    {
        std::string error = state_->controller.GetError();
        cancel();
        throw std::runtime_error(error);
    }
}
std::optional<std::string> controller_settings::poll()
{
    if(!state_->capturing)
    {
        return std::nullopt;
    }
    char status[260]{};
    if(state_->controller.ConfigPoll(status))
    {
        cancel();
        return std::string(status);
    }
    if(state_->controller.GetError())
    {
        std::string error = state_->controller.GetError();
        cancel();
        throw std::runtime_error(error);
    }
    return std::nullopt;
}
void controller_settings::cancel()
{
    if(state_->capturing)
    {
        state_->controller.ConfigEnd();
        state_->capturing = false;
    }
}
void controller_settings::accept()
{
    cancel();
    platform::SetSharedControllerConfig(state_->controller);
}
std::vector<std::string> controller_settings::objects()
{
    return { XBController::m_DeviceNameLookup, XBController::m_DeviceNameLookup + XBCTRL_OBJECT_COUNT };
}
} // namespace cxbx::frontend
