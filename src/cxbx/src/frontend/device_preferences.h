// SPDX-License-Identifier: MIT
#pragma once

#include "core/device_settings.h"
#include <filesystem>

namespace cxbx::frontend
{
std::filesystem::path DevicePreferencesFile();
bool ReadDevicePreferences(const std::filesystem::path& file, DeviceSettings& settings);
void WriteDevicePreferences(const std::filesystem::path& file, const DeviceSettings& settings);
} // namespace cxbx::frontend
