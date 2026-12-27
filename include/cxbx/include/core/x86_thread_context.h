// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>

namespace cxbx
{
// Integer and control fields in the Xbox x86 CONTEXT. Do not copy the host
// CONTEXT wholesale. Its remaining fields and layout belong to the backend.
struct X86ThreadContext
{
    static constexpr std::uint32_t Offset = 0x9c;
    std::uint32_t Edi, Esi, Ebx, Edx, Ecx, Eax;
    std::uint32_t Ebp, Eip, SegCs, EFlags, Esp, SegSs;
};
static_assert(sizeof(X86ThreadContext) == 12 * sizeof(std::uint32_t));
static_assert(X86ThreadContext::Offset + offsetof(X86ThreadContext, Eax) == 0xb0);
static_assert(X86ThreadContext::Offset + offsetof(X86ThreadContext, Eip) == 0xb8);
static_assert(X86ThreadContext::Offset + offsetof(X86ThreadContext, Esp) == 0xc4);
} // namespace cxbx
