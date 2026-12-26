// SPDX-License-Identifier: MIT
#pragma once

#include <cstdlib>
#include <cstring>

namespace cxbx::d3d8::vulkan
{
inline bool Enabled(const char* name)
{
    const char* value = std::getenv(name);
    return value && *value == '1' && std::strlen(value) < 8;
}
} // namespace cxbx::d3d8::vulkan
