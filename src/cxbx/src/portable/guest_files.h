// SPDX-License-Identifier: MIT
#pragma once

#include "guest_drive_layout.h"
#include "guest_handle_table.h"

#include <filesystem>
#include <fstream>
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
               std::uint32_t titleId, std::uint32_t version);
    IoResult Open(const char* name, std::uint32_t access, std::uint32_t disposition, std::uint32_t& handle);
    IoResult Transfer(std::uint32_t handle, std::span<char> buffer, bool write, std::optional<std::uint64_t> offset);
    std::uint32_t Close(std::uint32_t handle);
    std::uint32_t Duplicate(std::uint32_t handle, bool closeSource);

  private:
    struct File
    {
        std::fstream stream;
        bool readable{};
        bool writable{};
        std::uint64_t position{};
    };
    kernel::GuestHandleTable<File> handles;
    kernel::GuestDriveLayout drives;
    std::filesystem::path titleDirectory;
};
} // namespace cxbx::portable
