// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace cxbx::platform
{
// These handles also participate in native waits, duplication and close.
struct NativeTimer
{
    void* handle;
    static NativeTimer Create(bool manualReset);
    bool Cancel() const;
    bool Set(std::int64_t due, std::int32_t period, void* routine, void* context) const;
};
} // namespace cxbx::platform
