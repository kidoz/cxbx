// SPDX-License-Identifier: MIT
#include "core/environment.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#include <cstring>
#endif

namespace cxbx::platform
{
std::size_t ReadEnvironment(const char* name, char* buffer, std::size_t capacity) noexcept
{
    if(!name || !buffer || !capacity)
    {
        return 0;
    }
#ifdef _WIN32
    // A generated guest can have a stale CRT environment. Read the live
    // process value, including any settings supplied after CRT startup.
    const auto size = capacity > MAXDWORD ? MAXDWORD : static_cast<DWORD>(capacity);
    const auto length = GetEnvironmentVariableA(name, buffer, size);
    if(length && length < capacity)
    {
        return length;
    }
    buffer[0] = 0;
    return length;
#else
    const auto* value = std::getenv(name);
    const auto length = value ? std::strlen(value) : 0;
    if(length && length < capacity)
    {
        std::memcpy(buffer, value, length + 1);
        return length;
    }
    buffer[0] = 0;
    return length ? length + 1 : 0;
#endif
}

bool HasEnvironment(const char* name) noexcept
{
    if(!name)
    {
        return false;
    }
#ifdef _WIN32
    SetLastError(ERROR_SUCCESS);
    return GetEnvironmentVariableA(name, nullptr, 0) != 0 || GetLastError() == ERROR_SUCCESS;
#else
    return std::getenv(name) != nullptr;
#endif
}
} // namespace cxbx::platform
