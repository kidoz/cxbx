// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>

namespace cxbx::platform
{
// Returns the number of bytes copied, excluding the terminator. An unset
// or empty value returns zero. An undersized buffer is cleared and the
// required capacity (including the terminator) is returned.
std::size_t ReadEnvironment(const char* name, char* buffer, std::size_t capacity) noexcept;
bool HasEnvironment(const char* name) noexcept;

template <std::size_t N>
std::size_t ReadEnvironment(const char* name, char (&buffer)[N]) noexcept
{
    return ReadEnvironment(name, buffer, N);
}
// Use a setting only when the entire nonempty value fits.
template <std::size_t N>
bool ReadOption(const char* name, char (&buffer)[N]) noexcept
{
    const auto length = ReadEnvironment(name, buffer);
    return length && length < N;
}
} // namespace cxbx::platform
