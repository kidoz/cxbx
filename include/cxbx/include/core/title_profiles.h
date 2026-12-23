#pragma once

#include <cstdint>

namespace cxbx::titles
{

// The launcher and the emulation runtime must agree on guests that need
// physical RAM aliases installed before the first guest instruction.
inline constexpr std::uint32_t WhiteOut = 0x4B4E0001u;
inline constexpr std::uint32_t Burnout3 = 0x4541005Bu;

} // namespace cxbx::titles
