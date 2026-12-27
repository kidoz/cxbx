// SPDX-License-Identifier: MIT
#pragma once

#include "core/x86_exception.h"

struct _EXCEPTION_POINTERS;

namespace cxbx::platform
{
struct ExceptionHandlers
{
    bool (*watchdog)();
    void (*trace)(const X86Fault&);
    bool (*intercept)(X86Fault&);
    FaultAction (*dispatch)(X86Fault&, FaultStage);
};

const char* DescribeHostAddress(std::uint32_t address, char* buffer, std::size_t size);
void DumpHostStack(const X86ThreadContext& registers);
int FilterGuestException(_EXCEPTION_POINTERS* pointers);
void InstallUnhandledFilter();
void InstallExceptionHandlers(const ExceptionHandlers& handlers);
void RemoveExceptionHandlers();
} // namespace cxbx::platform
