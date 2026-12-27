// SPDX-License-Identifier: MIT
#pragma once

#include <cstdlib>

namespace cxbx::d3d8::vulkan
{
inline bool Enabled(const char* name)
{
    char value[8]{};
    std::size_t size = 0;
    return getenv_s(&size, value, sizeof(value), name) == 0 && value[0] == '1';
}
} // namespace cxbx::d3d8::vulkan
