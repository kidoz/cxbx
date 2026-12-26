#pragma once

#include "system_memory.h"

// Each guest process owns one session. Guest startup transfers the launch reservation.
cxbx::kernel::SystemMemory& EmuSystemArena();
