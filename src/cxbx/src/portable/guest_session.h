// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>

namespace cxbx::portable
{
struct Launch
{
    std::filesystem::path xbe;
    std::filesystem::path data;
    std::filesystem::path capture;
    bool window = false;
};

void Run(const Launch& launch);
} // namespace cxbx::portable
