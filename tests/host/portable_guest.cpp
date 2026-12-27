// SPDX-License-Identifier: MIT
#include "guest_files.h"
#include "guest_image.h"
#include "launch_files.h"
#include "core/xbe.h"

#include <array>
#include <cstring>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace cxbx::portable;
namespace
{
struct Directory
{
    fs::path path = cxbx::frontend::CreateLaunchDirectory(fs::temp_directory_path(), 73);
    ~Directory()
    {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

bool Load(const fs::path& path, bool debug)
{
    Xbe::Header header{};
    header.dwMagic = 0x48454258;
    header.dwBaseAddr = GuestImage::Base;
    header.dwSizeofHeaders = 4096;
    header.dwSizeofImage = 8192;
    header.dwCertificateAddr = 0x10200;
    header.dwSectionHeadersAddr = 0x10400;
    header.dwSections = 1;
    header.dwEntryAddr = 0x11000 ^ (debug ? XOR_EP_DEBUG : XOR_EP_RETAIL);
    header.dwKernelImageThunkAddr = 0x11004 ^ (debug ? XOR_KT_DEBUG : XOR_KT_RETAIL);
    Xbe::SectionHeader section{};
    section.dwFlags.bExecutable = 1;
    section.dwVirtualAddr = 0x11000;
    section.dwVirtualSize = 4096;
    section.dwRawAddr = 4096;
    section.dwSizeofRaw = 12;
    std::array<char, 4108> bytes{};
    std::memcpy(bytes.data(), &header, sizeof(header));
    std::memcpy(bytes.data() + 1024, &section, sizeof(section));
    const std::uint32_t item = 0x80000008;
    std::memcpy(bytes.data() + 4100, &item, sizeof(item));
    std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size());
    const auto image = LoadGuestImage(path);
    if(image.entry != 0x11000 || image.thunks != 0x11004 || image.bytes.size() != 8192 ||
       image.bytes.back() || image.imports != std::vector<std::uint32_t>{ 8 })
    {
        return false;
    }
    fs::resize_file(path, 4107);
    try
    {
        LoadGuestImage(path);
        return false;
    }
    catch(const std::runtime_error&)
    {
        return true;
    }
}
} // namespace

int main()
{
    const Directory dir;
    if(!Load(dir.path / "retail.xbe", false) || !Load(dir.path / "debug.xbe", true))
    {
        return 1;
    }
    GuestFiles files(dir.path, dir.path / "data", 42, 0);
    std::uint32_t handle = 0;
    constexpr auto access = 0xc0000000;
    if(files.Open("T:\\test.bin", access, 2, handle).information != 2 ||
       !files.Open("D:\\test.bin", access, 2, handle).status ||
       !files.Open("T:\\..\\bad", access, 2, handle).status)
    {
        return 2;
    }
    std::array<char, 4> bytes{ 't', 'e', 's', 't' };
    if(files.Transfer(handle, bytes, true, {}).information != 4 || files.Close(handle) ||
       files.Open("T:\\TEST.BIN", access, 1, handle).information != 1)
    {
        return 3;
    }
    const auto duplicate = files.Duplicate(handle, false);
    std::array<char, 2> half{};
    if(!duplicate || files.Transfer(handle, half, false, {}).information != 2 || half[0] != 't' ||
       files.Close(handle) || !files.Close(handle) ||
       files.Transfer(duplicate, half, false, {}).information != 2 || half[0] != 's' ||
       files.Transfer(duplicate, half, false, {}).status != 0xc0000011 ||
       files.Transfer(duplicate, half, false, 1).information != 2 || half[0] != 'e')
    {
        return 4;
    }
    const auto moved = files.Duplicate(duplicate, true);
    if(!moved || !files.Close(duplicate) || files.Close(moved))
    {
        return 5;
    }
    const auto source = dir.path / "source.bin";
    std::ofstream(source, std::ios::binary).write("abcdef", 6);
    GuestFiles overlay(dir.path, dir.path / "data", 42, 0, true);
    if(overlay.Open("D:\\source.bin", access, 1, handle).status ||
       overlay.Transfer(handle, bytes, true, {}).information != 4 || overlay.Close(handle) ||
       fs::file_size(source) != 6 || std::ifstream(source).get() != 'a' ||
       overlay.Open("d:\\SOURCE.bin", access, 1, handle).status ||
       overlay.Transfer(handle, half, false, {}).information != 2 || half[0] != 't')
    {
        return 6;
    }
    std::array<char, 56> info{};
    if(overlay.Information(handle, 14, half, false, false).status != 0xc0000004 ||
       overlay.Information(handle, 14, info, false, false).information != 8 || info[0] != 2 ||
       overlay.Information(handle, 20, info, true, false).status ||
       overlay.Information(handle, 5, info, false, false).information != 24 || info[8] != 2 ||
       overlay.Information(handle, 3, info, false, true).information != 24 ||
       overlay.Close(handle) || fs::file_size(source) != 6)
    {
        return 7;
    }
    const std::string target = "\\Device\\Harddisk0\\Partition1";
    if(overlay.Link("\\??\\q:", &target) || overlay.Open("Q:\\alias.bin", access | 0x10000, 2, handle).status ||
       overlay.Link("Q:", nullptr) || !overlay.Attributes("Q:\\alias.bin", info).status)
    {
        return 8;
    }
    const auto alias = overlay.Duplicate(handle, false);
    info[0] = 1;
    const auto path = "\\Device\\Harddisk0\\Partition1\\alias.bin";
    if(!alias || overlay.Information(handle, 13, info, true, false).status || overlay.Close(handle) ||
       overlay.Attributes(path, info).status || overlay.Close(alias) || !overlay.Attributes(path, info).status)
    {
        return 9;
    }

    // An independent DELETE-only open may outlive deletion through another
    // handle. It can query metadata but must never acquire a host data stream.
    constexpr auto filename = "T:\\test.bin";
    std::uint32_t metadata{};
    if(files.Open(filename, 0x110000, 1, metadata).status ||
       files.Information(metadata, 5, info, false, false).status ||
       files.Transfer(metadata, half, false, {}).status != 0xc0000022 ||
       files.Flush(metadata).status != 0xc0000022 ||
       files.Open(filename, 0x110000, 1, handle).status)
    {
        return 10;
    }
    info[0] = 1;
    if(files.Information(handle, 13, info, true, false).status ||
       files.Close(handle) || !files.Attributes(filename, info).status || files.Close(metadata))
    {
        return 11;
    }
    return 0;
}
