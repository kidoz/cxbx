// SPDX-License-Identifier: MIT
#pragma once

#include <excpt.h>

namespace cxbx::platform
{
// Native x86 only. Keep the SEH frame separate from the caller's C++
// objects. The action must not rely on destructor cleanup across a fault.
// Guest callers switch FS before entry and restore it after either result.
template <class Action>
__declspec(noinline) bool TryNativeCall(Action&& action, unsigned long* fault = nullptr)
{
    __try
    {
        action();
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER)
    {
        if(fault)
        {
            *fault = GetExceptionCode();
        }
        return false;
    }
}

template <class Result, class Action>
Result NativeCallOr(Result fallback, Action&& action)
{
    Result result = fallback;
    if(!TryNativeCall([&]
                      { result = action(); }))
    {
        return fallback;
    }
    return result;
}
} // namespace cxbx::platform
