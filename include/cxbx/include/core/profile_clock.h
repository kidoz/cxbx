// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>

namespace cxbx
{
// Keep the stored values trivial across the native x86 FS transition.
using ProfileTime = std::int64_t;
ProfileTime ProfileNow() noexcept;
} // namespace cxbx
