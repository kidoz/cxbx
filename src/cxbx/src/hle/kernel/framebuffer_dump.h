#pragma once

namespace cxbx::kernel
{
// The first live 640x480 BGRA allocation is a candidate scanout surface.
inline constexpr int FramebufferWidth = 640;
inline constexpr int FramebufferHeight = 480;
inline constexpr unsigned FramebufferBytes = FramebufferWidth * FramebufferHeight * 4;

void TrackFramebuffer(const void* address, unsigned bytes);
void RetireFramebuffer(const void* address);
} // namespace cxbx::kernel
