// SPDX-License-Identifier: MIT
#include "core/profile_clock.h"
#include <chrono>

namespace cxbx
{
ProfileTime ProfileNow() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace cxbx
