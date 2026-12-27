// SPDX-License-Identifier: MIT
#pragma once

#include "core/x86_exception.h"
#include <windows.h>

namespace cxbx::platform
{
// The native x86 build and WOW64 test contexts have the same guest fields.
// The 64-bit sampler uses its own full-width register representation.
#ifdef _WIN64
using NativeX86Context = WOW64_CONTEXT;
#else
using NativeX86Context = CONTEXT;
#endif

inline X86ThreadContext ReadRegisters(const NativeX86Context& native)
{
    return { native.Edi, native.Esi, native.Ebx, native.Edx, native.Ecx, native.Eax,
             native.Ebp, native.Eip, native.SegCs, native.EFlags, native.Esp, native.SegSs };
}

inline X86FloatingPoint BorrowFloatingPoint(NativeX86Context& native)
{
    // Bit 5 selects extended registers. The architecture bit is also set
    // for integer-only contexts and cannot indicate FXSAVE availability.
    auto extended = std::span<std::uint8_t>(native.ExtendedRegisters);
    return { native.FloatSave.StatusWord, native.FloatSave.TagWord, native.FloatSave.RegisterArea,
             (native.ContextFlags & 0x20u) ? extended : extended.first(0) };
}

inline void WriteRegisters(NativeX86Context& native, const X86ThreadContext& registers,
                           const X86FloatingPoint& floating)
{
    // Segment selectors, context flags and debug state stay with Windows.
    native.Edi = registers.Edi;
    native.Esi = registers.Esi;
    native.Ebx = registers.Ebx;
    native.Edx = registers.Edx;
    native.Ecx = registers.Ecx;
    native.Eax = registers.Eax;
    native.Ebp = registers.Ebp;
    native.Eip = registers.Eip;
    native.EFlags = registers.EFlags;
    native.Esp = registers.Esp;
    native.FloatSave.StatusWord = floating.status;
    native.FloatSave.TagWord = floating.tag;
}
} // namespace cxbx::platform
