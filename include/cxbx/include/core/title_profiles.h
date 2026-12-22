#pragma once

#include <cstdint>

namespace cxbx::titles
{

// The launcher and the emulation runtime must agree on guests that need
// physical RAM aliases installed before the first guest instruction.
inline constexpr std::uint32_t WhiteOut = 0x4B4E0001u;

} // namespace cxbx::titles
