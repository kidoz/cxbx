// SPDX-License-Identifier: MIT
#include "kernel_lifecycle.h"
#include "file_handles.h"
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>

int main(int argc, char** argv)
{
    if(argc != 4)
        return 1;

    using Root = cxbx::kernel::GuestFileRoot;
    const char* root = argv[1];
    const char* blocked = argv[2];
    const char* system = argv[3];
    SetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", nullptr);
    if(EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42))
        return 2;
    HANDLE disc = EmuHandleForGuestRoot(Root::XbeDirectory);
    if(!disc || EmuHandleForGuestRoot(Root::SystemPartition) != disc)
        return 3;
    bool readOnly = true;
    if(!EmuRootDirectoryIsAllowed(disc, readOnly) || readOnly)
        return 4;

    // The ISO cache publishes root-level files after the drive handle is open.
    try
    {
        const std::filesystem::path directory(root);
        std::filesystem::rename(directory / "asset.tmp", directory / "asset.bin");
    }
    catch(const std::exception& error)
    {
        std::fprintf(stderr, "Disc cache rename failed: %s\n", error.what());
        return 14;
    }

    if(!EmuMountUtilityDrive(true) || !EmuMountUtilityDrive(true))
    {
        return 15;
    }

    DWORD before = 0, after = 0;
    if(!GetProcessHandleCount(GetCurrentProcess(), &before))
        return 5;
    // The test fixture blocks the last cache mount with a regular file.
    for(int i = 0; i < 32; ++i)
    {
        const char* error = EmuInitializeGuestDrives(root, blocked, 1, 42);
        if(!error || std::strcmp(error, "Could not map Y:") != 0)
            return 6;
    }
    if(!GetProcessHandleCount(GetCurrentProcess(), &after) || after != before)
        return 7;
    if(EmuHandleForGuestRoot(Root::XbeDirectory) != disc || GetFileType(disc) != FILE_TYPE_DISK)
        return 8;

    SetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", system);
    if(EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42))
        return 9;
    if(!EmuRootDirectoryIsAllowed(EmuHandleForGuestRoot(Root::SystemPartition), readOnly) || !readOnly)
        return 10;
    char data[64] = "xboxdashdata.0000002a\\file";
    char menu[64] = "menu.xbe";
    if(!EmuResolveSystemDirectory(data, sizeof(data)) || std::strcmp(data, "XDASHDATA\\file") != 0 ||
       !EmuResolveSystemDirectory(menu, sizeof(menu)) || std::strcmp(menu, "XDASH\\menu.xbe") != 0)
        return 11;
    // An invalid partition must preserve the previous mapping too.
    SetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", "?:\\missing");
    if(!EmuInitializeGuestDrives(root, root, 1, 42))
        return 12;
    if(!GetProcessHandleCount(GetCurrentProcess(), &after) || after != before + 1)
        return 13;
    SetEnvironmentVariableA("CXBX_SYSTEM_PARTITION", nullptr);
    if(EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42, false, false) ||
       !EmuHandleForGuestRoot(Root::Partition5) || EmuHandleForGuestRoot(Root::ZCache) || EmuMountSecondaryUtilityDrive() ||
       !EmuMountUtilityDrive(false) || EmuSwapUtilityDrives() || !EmuMountSecondaryUtilityDrive())
    {
        return 17;
    }
    const auto oldZ = EmuHandleForGuestRoot(Root::ZCache);
    const auto oldN = EmuHandleForGuestRoot(Root::NCache);
    if(!oldN || oldN == oldZ || !EmuSwapUtilityDrives() ||
       EmuHandleForGuestRoot(Root::ZCache) != oldN || EmuHandleForGuestRoot(Root::NCache) != oldZ)
    {
        return 18;
    }
    const auto marker = std::filesystem::path(root) / "CxbxCacheN/1234abcd/retained";
    std::filesystem::create_directory(marker);
    if(EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42, true, false) ||
       EmuHandleForGuestRoot(Root::NCache) || !EmuMountSecondaryUtilityDrive() ||
       !std::filesystem::exists(marker) ||
       EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42, true, true) ||
       std::filesystem::exists(marker))
    {
        return 19;
    }
    // A second title starts with a different primary selection. Its clean
    // boot must leave both caches and the retained selection of the first intact.
    std::filesystem::create_directory(marker);
    if(EmuInitializeGuestDrives(root, root, 0x1234ABCF, 42, true, true) ||
       EmuHandleForGuestRoot(Root::Partition5) != EmuHandleForGuestRoot(Root::ZCache) ||
       !EmuMountSecondaryUtilityDrive() || EmuMountSecondaryUtilityDrive() || !EmuSwapUtilityDrives())
        return 20;
    const auto other = marker.parent_path().parent_path() / "1234abcf/retained";
    std::filesystem::create_directory(other);
    for(int launch = 0; launch < 3; ++launch)
    {
        if(EmuInitializeGuestDrives(root, root, 0x1234ABCD, 42, true, false) ||
           EmuHandleForGuestRoot(Root::Partition5) == EmuHandleForGuestRoot(Root::ZCache) ||
           !std::filesystem::exists(marker) || !std::filesystem::exists(other))
            return 21;
    }
    if(!EmuMountUtilityDrive(true) || std::filesystem::exists(marker) || !std::filesystem::exists(other))
        return 22;
    return 0;
}
