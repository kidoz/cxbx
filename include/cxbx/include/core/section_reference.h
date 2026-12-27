// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::kernel
{
// The first load restores the relocated snapshot. Only the last unload
// clears it. Publish the new count after the content and edge update.
template <class Update>
[[nodiscard]] bool ChangeSectionReference(std::uint32_t& references, bool load, Update update)
{
    if(load ? references == UINT32_MAX : references == 0)
    {
        return false;
    }
    if(references == (load ? 0u : 1u) && !update())
    {
        return false;
    }
    references = load ? references + 1 : references - 1;
    return true;
}
} // namespace cxbx::kernel
