// SPDX-License-Identifier: MIT
#ifndef CXBX_KERNEL_GUEST_DRIVE_LAYOUT_H
#define CXBX_KERNEL_GUEST_DRIVE_LAYOUT_H

#include <cstdint>
#include <filesystem>
#include <string>

namespace cxbx::kernel
{
// The caller opens the resulting directories using its native handle policy.
// A failed setup leaves the previously published layout alone.
struct GuestDriveLayout
{
    std::filesystem::path user, system, t, u, z, x, y;
    std::string dashboardDataName;
    bool recovery = false;

    const char* Prepare(const std::filesystem::path& dataRoot, const std::filesystem::path& systemRoot,
                        std::uint32_t titleId, std::uint32_t version);
    bool ResolveSystemDirectory(char* relative, std::size_t capacity) const;
};
} // namespace cxbx::kernel

#endif // CXBX_KERNEL_GUEST_DRIVE_LAYOUT_H
