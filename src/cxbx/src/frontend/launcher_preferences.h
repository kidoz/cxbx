// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cxbx::frontend
{
struct launcher_preferences
{
    int generation = 2; // manual, XBE directory, temporary directory
    bool trust_warning_seen = false;
    int launcher_debug = 0;
    int kernel_debug = 0;
    std::string launcher_log;
    std::string kernel_log;
    std::vector<std::string> recent_xbe;
    std::vector<std::string> recent_exe;
};

std::filesystem::path PreferencesFile();
bool ReadPreferences(const std::filesystem::path& file, launcher_preferences& preferences);
void WriteConfig(const std::filesystem::path& file, std::string_view contents);
void WritePreferences(const std::filesystem::path& file, const launcher_preferences& preferences);
} // namespace cxbx::frontend
