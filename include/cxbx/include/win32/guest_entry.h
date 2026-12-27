// SPDX-License-Identifier: MIT
#pragma once

#include "core/guest_thread_environment.h"

namespace cxbx::platform
{
// The caller prepares TLS and enters from the host role.
void EnterGuestMain(void (*entry)());
[[noreturn]] void EnterGuestWorker(kernel::GuestThreadStart start);
} // namespace cxbx::platform
