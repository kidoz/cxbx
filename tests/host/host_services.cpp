// SPDX-License-Identifier: MIT
#include "core/display_clock.h"
#include "guest_drive_layout.h"
#include "core/framebuffer_bitmap.h"
#include "framebuffer_dump.h"
#include <vector>
#include "launch_files.h"
#include "launcher_preferences.h"
#include "device_preferences.h"
#include "runtime_options.h"

#include <filesystem>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace cxbx::display;
static_assert(FieldAt(Clock::time_point{}) == Field{ 0 });
static_assert(ScanLineAt(Clock::time_point{}) == 0);
static_assert(ScanLineAt(Clock::time_point{} + std::chrono::milliseconds(10)) == 315);
static_assert(ScanLineAt(Clock::time_point{} + std::chrono::milliseconds(16)) == 0);
static_assert(ScanLineAt(Clock::time_point{} + std::chrono::milliseconds(17)) == 10);
static_assert(FieldAt(NextField(Clock::time_point{})) == Field{ 1 });
static_assert(FieldAt(NextField(Clock::time_point{} + std::chrono::milliseconds(999))) == Field{ 60 });

namespace
{
struct Directory
{
    fs::path path;
    ~Directory()
    {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

std::string Contents(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(input), {} };
}
} // namespace

int main()
{
    using namespace cxbx::frontend;
    const Directory dir{ CreateLaunchDirectory(fs::temp_directory_path(), 42) };
    const auto& root = dir.path;
    const auto system = CreateLaunchDirectory(root, 1);
    if(CreateLaunchDirectory(root, 1) == system)
    {
        return 1;
    }
    fs::create_directory(system / "XDASHDATA");
    fs::create_directory(system / "XDASH");
    cxbx::kernel::GuestDriveLayout layout;
    if(layout.Prepare(root, system, 0xabc, 42) || layout.t != root / "TDATA/00000abc" ||
       !fs::is_directory(layout.z / "CACHE") || fs::exists(layout.x / "CACHE") || !layout.recovery)
    {
        return 2;
    }
    char data[] = "XBOXdashdata.0000002a\\file";
    char dash[32] = "file";
    char small[] = "file";
    if(!layout.ResolveSystemDirectory(data, sizeof(data)) || std::string(data) != "XDASHDATA\\file" ||
       !layout.ResolveSystemDirectory(dash, sizeof(dash)) || std::string(dash) != "XDASH\\file" ||
       layout.ResolveSystemDirectory(small, sizeof(small)))
    {
        return 3;
    }
    fs::create_directory(system / "xboxdashdata.0000002a");
    if(layout.Prepare(root, system, 0xabc, 42) || layout.recovery || !layout.dashboardDataName.empty())
    {
        return 4;
    }
    std::ofstream(root / "UDATA/00000001") << "busy";
    if(!layout.Prepare(root, system, 1, 42) || layout.u != root / "UDATA/00000abc")
    {
        return 5;
    }
    const auto source = root / "source";
    const auto target = root / "target";
    AppendLogLine(source, "first");
    AppendLogLine(source, "second");
    std::ofstream(target) << "old";
    std::ofstream(root / "target.1.tmp") << "busy";
    try
    {
        StageRuntime(source, target, 1);
        return 6;
    }
    catch(const std::runtime_error&)
    {
        if(Contents(target) != "old" || Contents(root / "target.1.tmp") != "busy")
        {
            return 7;
        }
    }
    StageRuntime(source, target, 2);
    if(Contents(target) != "first\r\nsecond\r\n" || fs::exists(root / "target.2.tmp"))
    {
        return 8;
    }
    std::vector<unsigned char> pixels(cxbx::kernel::FramebufferBytes, 42);
    if(!WriteBitmap(root / "frame.bmp", pixels, cxbx::kernel::FramebufferWidth, cxbx::kernel::FramebufferHeight, RowOrder::TopDown))
    {
        return 10;
    }
    const auto bitmap = Contents(root / "frame.bmp");
    if(bitmap.size() != pixels.size() + 54 || !bitmap.starts_with("BM") ||
       bitmap[10] != 54 || bitmap[22] != 32 || static_cast<unsigned char>(bitmap[23]) != 0xfe ||
       bitmap[28] != 32 || bitmap[54] != 42 || bitmap.back() != 42)
    {
        return 11;
    }
    pixels[0] = 7;
    if(!WriteBitmap(root / "shadow.bmp", pixels, 640, 480, RowOrder::BottomUp) ||
       WriteBitmap(root / "shadow.bmp", pixels, 640, 481, RowOrder::BottomUp))
    {
        return 14;
    }
    const auto shadow = Contents(root / "shadow.bmp");
    if(shadow.size() != bitmap.size() || shadow[54] != 42 || shadow[shadow.size() - 640 * 4] != 7)
    {
        return 15;
    }
    const auto file = root / "config/launcher.conf";
    launcher_preferences original;
    original.kernel_log = R"(C:\my logs\kernel.log)";
    original.recent_xbe = { "first title.xbe", "second.xbe" };
    original.recent_exe = { "game.exe" };
    WritePreferences(file, original);
    original.generation = 1;
    original.launcher_debug = 2;
    original.trust_warning_seen = true;
    WritePreferences(file, original);
    launcher_preferences loaded;
    if(!ReadPreferences(file, loaded) || loaded.kernel_log != original.kernel_log || loaded.generation != 1 ||
       loaded.launcher_debug != 2 || !loaded.trust_warning_seen || !loaded.launcher_log.empty() ||
       loaded.recent_xbe != original.recent_xbe || loaded.recent_exe != original.recent_exe)
    {
        return 12;
    }
    std::ofstream(file) << "cxbx-launcher-v1\n2 0 0 0\n\"\"\n\"\"\n11\n";
    if(ReadPreferences(file, loaded) || loaded.generation != 1)
    {
        return 13;
    }
    const auto devices = root / "config/devices.conf";
    cxbx::DeviceSettings settings;
    settings.video.m_dwDisplayAdapter = 2;
    settings.video.m_bVSync = 1;
    std::memcpy(settings.controller.m_DeviceName[0], "Keyboard", 9);
    settings.controller.m_ObjectConfig[XBCTRL_OBJECT_A] = { 0, 30, DEVICE_FLAG_KEYBOARD };
    WriteDevicePreferences(devices, settings);
    cxbx::DeviceSettings copy;
    if(!ReadDevicePreferences(devices, copy) || copy != settings)
    {
        return 16;
    }
    settings.controller.m_ObjectConfig[XBCTRL_OBJECT_A].dwInfo = 256;
    try
    {
        WriteDevicePreferences(devices, settings);
        return 17;
    }
    catch(const std::runtime_error&)
    {
        cxbx::DeviceSettings unchanged;
        if(!ReadDevicePreferences(devices, unchanged) || unchanged != copy)
        {
            return 18;
        }
    }
    std::ofstream(devices) << "cxbx-devices-v1\n0 0 0 1\n";
    if(ReadDevicePreferences(devices, copy) || copy.video.m_dwDisplayAdapter != 2)
    {
        return 19;
    }
    const auto& configured = cxbx::runtime::Configure(1);
    return &configured == &cxbx::runtime::Current() && cxbx::runtime::ScanoutDumpBudget() > 0 ? 0 : 9;
}
