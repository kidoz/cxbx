#pragma once

// Reserve once, or adopt the launcher's existing reservation. The allocator
// still owns individual commits and the guest allocation records.
bool EmuEnsureSystemMemoryArena();
