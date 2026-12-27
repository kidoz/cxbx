// SPDX-License-Identifier: MIT
#pragma once

#include "core/guest_thread_environment.h"

namespace cxbx::platform
{
// The caller prepares TLS and enters from the host role.
void EnterGuestMain(void (*entry)());
[[noreturn]] void EnterGuestWorker(kernel::GuestThreadStart start);
// The guest caller pops one argument. Pass __builtin_frame_address(0) from the export.
void RaiseGuestStatus(std::uint32_t status, const void* frameAddress);
} // namespace cxbx::platform
