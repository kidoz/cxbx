// SPDX-License-Identifier: MIT
#pragma once

#include <exception>
#include <thread>
#include <utility>

namespace cxbx::platform
{
// Only for workers whose lifetime is independent of the caller.
template <class Routine>
[[nodiscard]] bool StartDetachedThread(Routine routine, void* context = nullptr) noexcept
{
    try
    {
        std::jthread worker(std::move(routine), context);
        worker.detach();
        return true;
    }
    catch(const std::exception&)
    {
        return false;
    }
}
} // namespace cxbx::platform
