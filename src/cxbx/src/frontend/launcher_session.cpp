// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbx->win_main.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#include "launcher_session.h"
#include "disc_image.h"
#include "win32/xbe_to_pe_converter.h"
#include "core/xbe.h"
#include <windows.h>
#include "core/exe.h"
#include "win32/guest_process.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>

namespace cxbx::frontend
{
static void AppendLogLine(const char* szLogFile, const char* szLine)
{
    if(szLogFile == NULL || szLogFile[0] == '\0')
    {
        return;
    }

    HANDLE hFile = CreateFile(szLogFile, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if(hFile == INVALID_HANDLE_VALUE)
    {
        return;
    }

    DWORD dwWritten = 0;
    WriteFile(hFile, szLine, (DWORD)strlen(szLine), &dwWritten, NULL);
    WriteFile(hFile, "\r\n", 2, &dwWritten, NULL);
    CloseHandle(hFile);
}

void configure_log_file(const char* szLogFile)
{
    if(szLogFile == NULL || szLogFile[0] == '\0')
    {
        return;
    }

    AppendLogLine(szLogFile, "--- cxbx launcher pre-crt log ---");

    SetEnvironmentVariable("CXBX_LOG_FILE", szLogFile);

    FILE* out = freopen(szLogFile, "a", stdout);
    if(out != NULL)
    {
        setvbuf(out, NULL, _IONBF, 0);
    }

    FILE* err = freopen(szLogFile, "a", stderr);
    if(err != NULL)
    {
        setvbuf(err, NULL, _IONBF, 0);
    }

    printf("\n--- cxbx launcher start ---\n");
}

struct launcher_session::impl
{
    std::unique_ptr<platform::disc_image> disc;
    std::unique_ptr<Xbe> xbe;
    std::string filename;
    bool dirty = false;
    std::unique_ptr<guest_process> process;
};

static void check(Error& object)
{
    if(object.GetError())
    {
        std::string error = object.GetError();
        object.ClearError();
        throw std::runtime_error(error);
    }
}

static std::string absolute_path(const std::string& path)
{
    char result[MAX_PATH];
    DWORD length = GetFullPathNameA(path.c_str(), MAX_PATH, result, nullptr);
    if(path.empty() || length == 0 || length >= MAX_PATH)
    {
        throw std::runtime_error("A nonempty path shorter than 260 bytes is required.");
    }
    return result;
}

static void remember(std::vector<std::string>& recent, const std::string& path)
{
    std::erase_if(recent, [&](const auto& entry)
                  { return _stricmp(entry.c_str(), path.c_str()) == 0; });
    recent.insert(recent.begin(), path);
    if(recent.size() > 10)
    {
        recent.resize(10);
    }
}

launcher_session::launcher_session() : state_(std::make_unique<impl>())
{
    HKEY key;
    if(RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\cxbx", 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS)
    {
        return;
    }
    auto number = [&](const char* name, int fallback, int maximum)
    {
        DWORD value = fallback, size = sizeof(value);
        if(RegGetValueA(key, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS || value > static_cast<DWORD>(maximum))
        {
            return fallback;
        }
        return static_cast<int>(value);
    };
    auto string = [&](const char* name)
    {
        char value[260] = {};
        DWORD size = sizeof(value);
        if(RegGetValueA(key, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS)
        {
            return std::string{};
        }
        return std::string(value);
    };
    preferences.generation = number("AutoConvertToExe", 2, 2);
    preferences.trust_warning_seen = number("TrustWarningSeen", 0, 1) != 0;
    preferences.launcher_debug = number("CxbxDebug", 0, 2);
    preferences.kernel_debug = number("KrnlDebug", 0, 2);
    preferences.launcher_log = string("CxbxDebugFilename");
    preferences.kernel_log = string("KrnlDebugFilename");
    for(auto [name, entries] : { std::pair{ "RecentXbe", &preferences.recent_xbe }, { "RecentExe", &preferences.recent_exe } })
    {
        int count = number(name, 0, 10);
        for(int i = 0; i < count; ++i)
        {
            auto value = string((std::string(name) + std::to_string(i)).c_str());
            if(!value.empty())
            {
                entries->push_back(value);
            }
        }
    }
    RegCloseKey(key);
}

launcher_session::~launcher_session() = default;

void launcher_session::persist_preferences()
{
    HKEY key;
    if(RegCreateKeyExA(HKEY_CURRENT_USER, "Software\\cxbx", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
    {
        throw std::runtime_error("Could not save launcher preferences.");
    }
    bool success = true;
    auto number = [&](const char* name, DWORD value)
    { success &= RegSetValueExA(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS; };
    auto string = [&](const char* name, const std::string& value)
    { success &= RegSetValueExA(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), static_cast<DWORD>(value.size()) + 1u) == ERROR_SUCCESS; };
    number("AutoConvertToExe", preferences.generation);
    number("TrustWarningSeen", preferences.trust_warning_seen);
    number("CxbxDebug", preferences.launcher_debug);
    number("KrnlDebug", preferences.kernel_debug);
    string("CxbxDebugFilename", preferences.launcher_log);
    string("KrnlDebugFilename", preferences.kernel_log);
    for(auto [name, entries] : { std::pair{ "RecentXbe", &preferences.recent_xbe }, { "RecentExe", &preferences.recent_exe } })
    {
        number(name, static_cast<DWORD>(entries->size()));
        for(size_t i = 0; i < entries->size(); ++i)
        {
            string((std::string(name) + std::to_string(i)).c_str(), (*entries)[i]);
        }
    }
    RegCloseKey(key);
    if(!success)
    {
        throw std::runtime_error("Could not save all launcher preferences.");
    }
}

bool is_disc_image(const std::string& path)
{
    const auto dot = path.find_last_of('.');
    if(dot == std::string::npos)
    {
        return false;
    }
    const auto* suffix = path.c_str() + dot;
    return _stricmp(suffix, ".iso") == 0 || _stricmp(suffix, ".xiso") == 0;
}

bool launcher_session::disc() const
{
    return state_->disc != nullptr;
}

void launcher_session::open(const std::string& path, bool import_exe)
{
    if(running())
    {
        throw std::runtime_error("Close the guest before opening another title.");
    }
    auto full = absolute_path(path);
    std::unique_ptr<platform::disc_image> image;
    std::unique_ptr<Xbe> candidate;
    if(import_exe)
    {
        Exe exe(full.c_str());
        check(exe);
        candidate = std::make_unique<Xbe>(&exe, "Untitled", true);
    }
    else
    {
        if(is_disc_image(full))
        {
            image = std::make_unique<platform::disc_image>(full);
        }
        candidate = std::make_unique<Xbe>(image ? image->executable().c_str() : full.c_str());
    }
    check(*candidate);
    state_->xbe = std::move(candidate);
    state_->disc = std::move(image);
    state_->filename = import_exe ? std::string{} : full;
    state_->dirty = import_exe;
    remember(import_exe ? preferences.recent_exe : preferences.recent_xbe, full);
}

void launcher_session::close()
{
    if(running())
    {
        throw std::runtime_error("Close the guest before closing its document.");
    }
    state_->xbe.reset();
    state_->disc.reset();
    state_->filename.clear();
    state_->dirty = false;
}

void launcher_session::save(const std::string& path)
{
    if(!loaded())
    {
        throw std::runtime_error("Open an XBE first.");
    }
    auto full = absolute_path(path);
    if(is_disc_image(full))
    {
        throw std::runtime_error("Choose an XBE file. Disc images are read-only.");
    }
    state_->xbe->Export(full.c_str());
    check(*state_->xbe);
    state_->filename = full;
    state_->disc.reset();
    // Save As changes the directory used by the guest's file APIs too.
    const auto slash = full.find_last_of('\\');
    const auto directory = full.substr(0, slash + 1);
    memset(state_->xbe->m_szPath, 0, sizeof(state_->xbe->m_szPath));
    memcpy(state_->xbe->m_szPath, directory.c_str(), directory.size());
    state_->dirty = false;
    remember(preferences.recent_xbe, full);
}

void launcher_session::export_exe(const std::string& path)
{
    if(!loaded())
    {
        throw std::runtime_error("Open an XBE first.");
    }
    auto full = absolute_path(path);
    std::string log = preferences.kernel_log.empty() ? "" : absolute_path(preferences.kernel_log);
    if(preferences.kernel_debug == DM_FILE && log.empty())
    {
        throw std::runtime_error("Choose a kernel log file in preferences.");
    }
    // The converter copies the entire legacy 260-byte field into its prolog.
    char log_field[260]{};
    memcpy(log_field, log.c_str(), log.size() + 1);
    EmuExe exe(state_->xbe.get(), static_cast<DebugMode>(preferences.kernel_debug), log_field);
    check(exe);
    exe.Export(full.c_str());
    check(exe);
}

bool launcher_session::loaded() const
{
    return state_->xbe != nullptr;
}
bool launcher_session::dirty() const
{
    return state_->dirty;
}
bool launcher_session::running() const
{
    return state_->process != nullptr;
}
std::string launcher_session::path() const
{
    return state_->filename;
}

launcher_title_info launcher_session::info() const
{
    launcher_title_info result;
    if(!loaded())
    {
        return result;
    }
    // The ASCII title is a fixed 40-byte field that need not be terminated.
    const auto& title = state_->xbe->m_szAsciiTitle;
    result.title.assign(std::begin(title), std::find(std::begin(title), std::end(title), '\0'));
    result.title_id = static_cast<std::uint32_t>(state_->xbe->m_Certificate.dwTitleId);
    result.limited_memory = state_->xbe->m_Header.dwInitFlags.bLimit64MB != 0;
    result.debug = (state_->xbe->m_Header.dwEntryAddr ^ XOR_EP_RETAIL) > 0x01000000;
    return result;
}

std::string launcher_session::description() const
{
    if(!loaded())
    {
        return "Open an Xbox executable or disc image to begin.";
    }
    const auto details = info();
    char info[512];
    snprintf(info, sizeof(info), "%s\nTitle ID: %08X   Sections: %lu\n%s | %s\n%s%s", details.title.c_str(),
             static_cast<unsigned>(details.title_id), state_->xbe->m_Header.dwSections,
             details.limited_memory ? "64 MB limit" : "More than 64 MB allowed",
             details.debug ? "Debug" : "Retail",
             state_->filename.empty() ? "Unsaved XBE" : state_->filename.c_str(), dirty() ? " (modified)" : "");
    return info;
}

std::array<std::uint32_t, 1700> launcher_session::logo() const
{
    std::array<std::uint32_t, 1700> result{};
    if(loaded())
    {
        uint08 gray[1700] = {};
        state_->xbe->ExportLogoBitmap(gray);
        for(size_t i = 0; i < result.size(); ++i)
        {
            result[i] = 0xff000000u | (gray[i] * 0x010101u);
        }
    }
    return result;
}

void launcher_session::patch_memory()
{
    if(loaded())
    {
        state_->xbe->m_Header.dwInitFlags.bLimit64MB = !state_->xbe->m_Header.dwInitFlags.bLimit64MB;
        state_->dirty = true;
    }
}

void launcher_session::patch_debug()
{
    if(loaded())
    {
        state_->xbe->m_Header.dwEntryAddr ^= XOR_EP_RETAIL ^ XOR_EP_DEBUG;
        state_->xbe->m_Header.dwKernelImageThunkAddr ^= XOR_KT_RETAIL ^ XOR_KT_DEBUG;
        state_->dirty = true;
    }
}

void launcher_session::dump(const std::string& path)
{
    if(!loaded())
    {
        throw std::runtime_error("Open an XBE first.");
    }
    FILE* file = path.empty() ? stdout : fopen(absolute_path(path).c_str(), "w");
    if(!file)
    {
        throw std::runtime_error("Could not open information file.");
    }
    state_->xbe->DumpInformation(file);
    bool failed = ferror(file) != 0;
    if(file != stdout)
    {
        failed |= fclose(file) != 0;
    }
    if(failed)
    {
        throw std::runtime_error("Could not write information file.");
    }
}

void launcher_session::logo_file(const std::string& path, bool importing)
{
    if(!loaded())
    {
        throw std::runtime_error("Open an XBE first.");
    }
    auto full = absolute_path(path);
    using file_ptr = std::unique_ptr<FILE, decltype(&fclose)>;
    file_ptr file(fopen(full.c_str(), importing ? "rb" : "wb"), fclose);
    if(!file)
    {
        throw std::runtime_error("Could not open bitmap file.");
    }
    BITMAPFILEHEADER header{};
    BITMAPINFOHEADER info{};
    std::array<unsigned char, 5100> pixels{};
    uint08 gray[1700]{};
    if(importing)
    {
        if(fread(&header, sizeof(header), 1, file.get()) != 1 || fread(&info, sizeof(info), 1, file.get()) != 1 ||
           header.bfType != 0x4d42 || info.biSize != sizeof(info) || info.biWidth != 100 ||
           (info.biHeight != 17 && info.biHeight != -17) || info.biBitCount != 24 || info.biPlanes != 1 || info.biCompression != BI_RGB ||
           header.bfOffBits < sizeof(header) + sizeof(info) || header.bfOffBits > 1024 * 1024 ||
           fseek(file.get(), static_cast<long>(header.bfOffBits), SEEK_SET) != 0 || fread(pixels.data(), pixels.size(), 1, file.get()) != 1)
        {
            throw std::runtime_error("Logo must be an uncompressed 100 x 17, 24-bit BMP.");
        }
        for(int y = 0; y < 17; ++y)
        {
            for(int x = 0; x < 100; ++x)
            {
                int offset = ((info.biHeight < 0 ? y : 16 - y) * 100 + x) * 3;
                gray[y * 100 + x] = static_cast<uint08>((pixels[offset] + pixels[offset + 1] + pixels[offset + 2]) / 3);
            }
        }
        state_->xbe->ImportLogoBitmap(gray);
        check(*state_->xbe);
        state_->dirty = true;
    }
    else
    {
        state_->xbe->ExportLogoBitmap(gray);
        check(*state_->xbe);
        for(size_t i = 0; i < pixels.size(); ++i)
        {
            pixels[i] = gray[i / 3];
        }
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(info);
        header.bfSize = header.bfOffBits + static_cast<DWORD>(pixels.size());
        info.biSize = sizeof(info);
        info.biWidth = 100;
        info.biHeight = -17;
        info.biPlanes = 1;
        info.biBitCount = 24;
        info.biSizeImage = static_cast<DWORD>(pixels.size());
        if(fwrite(&header, sizeof(header), 1, file.get()) != 1 || fwrite(&info, sizeof(info), 1, file.get()) != 1 ||
           fwrite(pixels.data(), pixels.size(), 1, file.get()) != 1 || fflush(file.get()) != 0)
        {
            throw std::runtime_error("Could not write logo bitmap.");
        }
    }
}

void launcher_session::start(const std::string& manual_path)
{
    if(running())
    {
        throw std::runtime_error("A guest is already running.");
    }
    if(!loaded() || state_->filename.empty())
    {
        throw std::runtime_error("Save the XBE before starting emulation.");
    }
    std::string output;
    if(preferences.generation == 0)
    {
        output = absolute_path(manual_path);
    }
    else if(preferences.generation == 1)
    {
        const auto dot = state_->filename.find_last_of('.');
        const auto slash = state_->filename.find_last_of("\\/");
        output = state_->filename.substr(0, dot > slash ? dot : std::string::npos) + ".exe";
    }
    auto guest = std::make_unique<guest_process>(state_->filename, std::move(output));
    export_exe(guest->executable());
    guest->start(state_->xbe->m_szPath, disc() ? state_->filename.c_str() : "", state_->xbe->m_Certificate.dwTitleId);
    state_->process = std::move(guest);
}

std::optional<std::uint32_t> launcher_session::poll_exit()
{
    if(!running())
    {
        return std::nullopt;
    }
    const auto code = state_->process->exit_code(false);
    if(code)
    {
        state_->process.reset();
    }
    return code;
}

int launcher_session::wait()
{
    if(!running())
    {
        return 1;
    }
    const auto code = state_->process->exit_code(true);
    state_->process.reset();
    return static_cast<int>(code.value_or(1));
}

int run_xbe_batch(const char* path, const char* log)
{
    try
    {
        launcher_session session;
        session.preferences.generation = 2;
        session.preferences.kernel_debug = log && *log ? DM_FILE : DM_NONE;
        session.preferences.kernel_log = log ? log : "";
        session.open(path);
        session.start();
        int code = session.wait();
        printf("cxbx: batch process exited with code %lu.\n", static_cast<unsigned long>(code));
        return code;
    }
    catch(const std::exception& error)
    {
        printf("cxbx: %s\n", error.what());
        return 1;
    }
}
} // namespace cxbx::frontend
