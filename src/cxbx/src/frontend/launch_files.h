// SPDX-License-Identifier: MIT
#ifndef CXBX_FRONTEND_LAUNCH_FILES_H
#define CXBX_FRONTEND_LAUNCH_FILES_H

#include <filesystem>
#include <string_view>

namespace cxbx::frontend
{
// The launcher chooses the process and names. These operations only manage
// files in its staging directory.
std::filesystem::path CreateLaunchDirectory(const std::filesystem::path& root, unsigned long processId);
void StageRuntime(const std::filesystem::path& module, const std::filesystem::path& target, unsigned long processId);
void AppendLogLine(const std::filesystem::path& file, std::string_view line);
} // namespace cxbx::frontend

#endif // CXBX_FRONTEND_LAUNCH_FILES_H
