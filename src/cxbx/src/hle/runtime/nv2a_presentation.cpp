#include "nv2a_presentation.h"
#include "../d3d8/host_backend.h"
#include "core/nv2a_raster.h"

#include <algorithm>
#include <thread>

namespace cxbx::nv2a
{
ScanoutGeometry Scanout(std::uint32_t pitch, std::uint32_t clipHeight, std::uint32_t allocationBytes, std::uint32_t format)
{
    const bool rgb565 = format == 0x11u; // D3DFMT_LIN_R5G6B5
    const auto bytesPerPixel = rgb565 ? 2u : 4u;
    pitch = pitch ? pitch : 640u * bytesPerPixel;
    const auto width = pitch / bytesPerPixel;
    if(!width || width > 4096 || pitch % bytesPerPixel)
    {
        return {};
    }
    const auto height = clipHeight ? clipHeight : allocationBytes / pitch;
    return { width, (std::min)(height ? height : 480u, 2048u), pitch, rgb565 };
}

// A validated AA resolve replaces the entire scanout range in guest RAM.
// The GPU image remains live. Only its redundant copy to RAM can be skipped.
void Presentation::FlushBeforeOverwrite(Address destination, Address bytes)
{
    resolvedSource_ = 0;
    if(target_.Host == destination && target_.Pitch &&
       static_cast<unsigned>(target_.Height) <= bytes / target_.Pitch)
    {
        target_ = {};
        previous_ = {};
        return;
    }
    Flush();
}

// A pass may sample its own color surface without changing render targets.
// Refresh guest memory once before gathering any sampler data for that draw.
bool Presentation::SnapshotForSampling(Address offset)
{
    if(!offset || offset != target_.Offset || !target_.Host)
    {
        return false;
    }
    if(target_.colorDirty)
    {
        if(!ReadBack())
        {
            return false;
        }
        target_.colorDirty = false;
    }
    return true;
}

// Native push buffers can alternate between the display and smaller
// render targets. Complete the old color image in guest memory before
// resolving texture inputs for the next surface or presenting a flip.
void Presentation::Flush()
{
    resolvedSource_ = 0;
    auto& S = target_;
    if(!S.Host)
    {
        previous_.mirrored = false;
        return;
    }
    if(S.colorDirty)
    {
        S.mirrored = ReadBack() && !S.Rgb565;
    }
    previous_ = S;
    S = {};
}

bool Presentation::ReadBack()
{
    const auto& S = target_;
    unsigned W = 0, H = 0;
    if(cxbx::d3d8::HostBackendCurrentTargetSize(&W, &H) &&
       W == static_cast<unsigned>(S.Width) && H == static_cast<unsigned>(S.Height) &&
       map_(S.Host, S.Pitch * H) == S.Host)
    {
        if(S.Rgb565)
        {
            // Vulkan readback is BGRA8 even when the guest binds a 16-bit
            // render texture. Never write a 32-bit row into its half pitch.
            pixels_.resize(W * H);
            if(cxbx::d3d8::HostBackendReadFrame(pixels_.data(), W * 4))
            {
                std::transform(pixels_.begin(), pixels_.end(), reinterpret_cast<std::uint16_t*>(static_cast<std::uintptr_t>(S.Host)),
                               cxbx::nv2a::PackRgb565);
                return true;
            }
        }
        else
        {
            return cxbx::d3d8::HostBackendReadFrame(reinterpret_cast<void*>(static_cast<std::uintptr_t>(S.Host)), S.Pitch);
        }
    }
    return false;
}

bool Presentation::Bind(const PgraphSurfaceState& Surface, Address Host, int Width, int Height)
{
    // A cached target can be taller than a clipped pass, but an empty
    // rectangle must never be treated as a successful bind.
    if(Width <= 0 || Height <= 0 || Width > 4096 || Height > 4096)
    {
        return false;
    }
    auto& S = target_;
    const auto ColorFormat = Surface.format & 0xFu;
    const auto AaMode = (Surface.format >> 12u) & 0xFu;
    // AA1 stores two samples per pixel. Render at logical resolution and
    // keep the guest row stride for the existing scanout resolve.
    const bool Rgb565 = ColorFormat == 3 && AaMode == 0;
    const bool Supported = (ColorFormat == 8 || ColorFormat == 4 || Rgb565) &&
                           Surface.colorPitch == static_cast<Address>(Width) * (Rgb565 ? 2u : AaMode == 1 ? 8u
                                                                                                          : 4u);
    if(Supported && Host && S.Host == Host && S.Width == Width && S.Height >= Height &&
       S.Pitch == Surface.colorPitch && S.Rgb565 == Rgb565)
    {
        return true;
    }
    Flush();
    unsigned W = 0, H = 0;
    if(!Host || !Supported ||
       map_(Host, Surface.colorPitch * Height) != Host ||
       !cxbx::d3d8::HostBackendTargetSize(&W, &H))
    {
        return false;
    }
    // The dashboard draws at twice the scanout dimensions and resolves
    // through a textured triangle. Keep the existing limit for other shapes.
    const bool doubleSize = AaMode == 0 && !Rgb565 &&
                            static_cast<unsigned>(Width) == W * 2 &&
                            static_cast<unsigned>(Height) == H * 2;
    if(!doubleSize && static_cast<unsigned>(Width * Height) > W * H * 2)
    {
        return false;
    }
    // Clipping changes between the scene and HUD passes. Resizing the
    // render target on each change would discard the preceding draws.
    if(Width == static_cast<int>(W) && Height < static_cast<int>(H))
    {
        Address Size = 0;
        const Address Base = block_(Host, &Size);
        if(Base && cxbx::nv2a::IsScanoutBuffer(Size, Host - Base, Surface.colorPitch, H))
        {
            Height = static_cast<int>(H);
        }
    }
    void* Key = Width == static_cast<int>(W) && Height == static_cast<int>(H)
                    ? nullptr
                    : reinterpret_cast<void*>(static_cast<std::uintptr_t>(Surface.colorOffset));
    if(!cxbx::d3d8::HostBackendSetRenderTarget(Key, Width, Height, nullptr, Key) ||
       !cxbx::d3d8::HostBackendCurrentTargetSize(&W, &H) ||
       Width != static_cast<int>(W) || Height != static_cast<int>(H))
    {
        return false;
    }
    S = { Host, Width, Height, Surface.colorPitch, Rgb565 };
    S.Offset = Surface.colorOffset;
    return true;
}

void Presentation::RememberResolve(Address source, Address destination)
{
    resolvedSource_ = 0;
    if(previous_.Host == source && previous_.Width == 640 && previous_.Height == 480 &&
       previous_.Pitch == 5120 && previous_.mirrored && !target_.Host && destination && source != destination)
    {
        resolvedSource_ = source;
        resolvedDestination_ = destination;
    }
    previous_.mirrored = false;
}

bool Presentation::TakeResolve(Address source, Address destination)
{
    const bool match = resolvedSource_ && resolvedSource_ == source && resolvedDestination_ == destination;
    resolvedSource_ = 0;
    return match;
}

void Presentation::WaitForFlip()
{
    // The synchronous pusher retires flips immediately. Limit native
    // presentation to one per display tick, skipping elapsed intervals.
    using Clock = std::chrono::steady_clock;
    constexpr auto Period = std::chrono::nanoseconds(1'000'000'000 / 60);
    const auto Now = Clock::now();
    if(Now < next_)
    {
        std::this_thread::sleep_until(next_);
    }
    next_ = Now >= next_ + Period ? Now + Period : next_ + Period;
}
} // namespace cxbx::nv2a
