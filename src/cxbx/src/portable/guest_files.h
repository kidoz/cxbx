// SPDX-License-Identifier: MIT
#pragma once

#include "guest_drive_layout.h"
#include "guest_handle_table.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <optional>
#include <span>

namespace cxbx::portable
{
struct IoResult
{
    std::uint32_t status{};
    std::uint32_t information{};
};

// Single guest owner. Duplicates share one file position.
class GuestFiles
{
  public:
    GuestFiles(const std::filesystem::path& title, const std::filesystem::path& data,
               std::uint32_t titleId, std::uint32_t version, bool overlay = false);
    std::uint32_t Link(const std::string& name, const std::string* target);
    std::uint32_t OpenObject(const std::string& name, bool directory, std::uint32_t& handle);
    std::uint32_t NextLink(std::uint32_t handle, std::uint32_t index, char& letter) const;
    IoResult Information(std::uint32_t handle, std::uint32_t type, std::span<char> buffer, bool set, bool volume);
    IoResult Directory(std::uint32_t handle, std::span<char> buffer, const std::string& mask, bool restart);
    IoResult Attributes(const char* name, std::span<char> buffer);
    IoResult Open(const char* name, std::uint32_t access, std::uint32_t disposition, std::uint32_t& handle, std::uint32_t options = 0);
    IoResult Transfer(std::uint32_t handle, std::span<char> buffer, bool write, std::optional<std::uint64_t> offset);
    std::uint32_t Count() const { return handles.PublishedCount(); }
    bool Asynchronous(std::uint32_t handle) const
    {
        const auto file = handles.Pin(handle);
        return file && file->asynchronous;
    }
    IoResult Flush(std::uint32_t handle);
    IoResult Control(std::uint32_t handle, std::uint32_t code, std::span<char> buffer);
    std::optional<std::string> LinkTarget(std::uint32_t handle) const;
    std::uint32_t Close(std::uint32_t handle);
    std::uint32_t Duplicate(std::uint32_t handle, bool closeSource);

  private:
    struct File
    {
        std::filesystem::path path;
        bool directory{};
        bool removable{};
        bool deletePending{};
        std::optional<std::filesystem::directory_iterator> cursor;
        std::string mask;
        std::string target;
        std::fstream stream;
        bool asynchronous{};
        bool readable{};
        bool writable{};
        std::uint64_t position{};
    };
    kernel::GuestHandleTable<File> handles;
    kernel::GuestDriveLayout drives;
    std::filesystem::path titleDirectory, overlayDirectory;
    std::map<char, std::string> links;
    std::uint32_t Resolve(const char* name, bool writable, std::filesystem::path& target, bool allowRoot = false) const;
};
} // namespace cxbx::portable
