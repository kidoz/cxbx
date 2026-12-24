#pragma once

#include "guest_file_path.h"
#include <string_view>

namespace cxbx::kernel
{
[[nodiscard]] constexpr bool IsValidObjectName(std::string_view Name)
{
    if(Name.empty() || Name[0] != '\\')
        return false;

    if(Name.size() > 1 && Name[Name.size() - 1] == '\\')
        return false;

    for(size_t i = 0; i < Name.size(); i++)
    {
        if(Name[i] == ':')
            return false;

        if(Name[i] == '\\' && i + 1 < Name.size() && Name[i + 1] == '\\')
            return false;
    }

    return true;
}

[[nodiscard]] constexpr bool IsValidSymbolicLinkName(std::string_view Name)
{
    if(Name.size() == 6 && Name.compare(0, 4, "\\??\\") == 0 && Name[5] == ':')
    {
        return cxbx::kernel::IsAsciiLetter(Name[4]);
    }

    return IsValidObjectName(Name);
}

[[nodiscard]] constexpr bool IsKnownDirectoryObject(std::string_view Name)
{
    return Name == "\\" ||
           Name == "\\??" ||
           Name == "\\Device" ||
           Name == "\\Device\\Harddisk0";
}

inline constexpr std::string_view GuestDevices[] = {
    "\\Device\\CdRom0",
    "\\Device\\Harddisk0\\Partition1",
    "\\Device\\Harddisk0\\Partition2",
    "\\Device\\Harddisk0\\Partition3",
    "\\Device\\Harddisk0\\Partition4",
    "\\Device\\Harddisk0\\Partition5",
    "\\Device\\Harddisk0\\Partition6",
    "\\Device\\Harddisk0\\Partition7",
};

[[nodiscard]] constexpr bool IsKnownDeviceObject(std::string_view name)
{
    for(auto device : GuestDevices)
        if(name == device)
            return true;
    return false;
}

[[nodiscard]] constexpr bool ObjectNameIsBelowKnownDevice(std::string_view name)
{
    for(auto device : GuestDevices)
        if(name.size() > device.size() && name.starts_with(device) && name[device.size()] == '\\')
            return true;
    return false;
}

[[nodiscard]] constexpr std::string_view ObjectParentPath(std::string_view name)
{
    const auto slash = name.rfind('\\');
    return slash == name.npos ? std::string_view{} : name.substr(0, slash == 0 ? 1 : slash);
}
} // namespace cxbx::kernel
