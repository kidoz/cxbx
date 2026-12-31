#include "nv2a_presentation.h"
#include "../d3d8/host_backend.h"
#include "core/nv2a_raster.h"

#include <algorithm>
#include <thread>

namespace cxbx::nv2a
{
ScanoutGeometry Scanout(std::uint32_t pitch, std::uint32_t clipHeight, std::uint32_t allocationBytes, std::uint32_t format,
                        std::uint32_t offset, std::uint32_t displayHeight)
{
    const bool rgb565 = format == 0x11u; // D3DFMT_LIN_R5G6B5
    const auto bytesPerPixel = rgb565 ? 2u : 4u;
    pitch = pitch ? pitch : 640u * bytesPerPixel;
    const auto width = pitch / bytesPerPixel;
    if(!width || width > 4096 || pitch % bytesPerPixel)
    {
        return {};
    }
    // A HUD pass can leave a narrow clip at flip time. The display still
    // scans a full buffer when the allocation contains aligned frames.
    if(clipHeight < displayHeight && IsScanoutBuffer(allocationBytes, offset, pitch, displayHeight))
        clipHeight = displayHeight;
    const auto height = clipHeight ? clipHeight : allocationBytes / pitch;
    return { width, (std::min)(height ? height : 480u, 2048u), pitch, rgb565 };
}

// A validated AA resolve replaces the entire scanout range in guest RAM.
// The GPU image remains live. Only its redundant copy to RAM can be skipped.
void Presentation::FlushBeforeOverwrite(Address destination, Address bytes)
{
    resolvedSource_ = 0;
    if(!suspended_.Host && target_.Host == destination && target_.Pitch &&
       static_cast<unsigned>(target_.Height) <= bytes / target_.Pitch)
    {
        target_ = {};
        previous_ = {};
        shadowOffset_ = 0;
        return;
    }
    Flush();
}

// A pass may sample its own color surface without changing render targets.
// Refresh guest memory once before gathering any sampler data for that draw.
bool Presentation::SnapshotForSampling(Address offset)
{
    const bool inside = target_.atlas && offset >= target_.Offset &&
                        offset - target_.Offset < target_.Pitch * static_cast<Address>(target_.Height);
    if(!offset || !target_.Host || (offset != target_.Offset && !inside))
    {
        return false;
    }
    return EnsureColorReadable();
}

bool Presentation::PrepareBlitSource(Address host)
{
    // IMAGE_BLIT reads guest RAM. Match the resolved DMA address, including
    // the source origin, against the active renderer image.
    if(!target_.Host || host < target_.Host ||
       host - target_.Host >= target_.Pitch * static_cast<Address>(target_.Height))
    {
        return true;
    }
    return EnsureColorReadable();
}

bool Presentation::EnsureColorReadable()
{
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
    shadowOffset_ = 0;
    // Unexpected surface switch or flip while drawing a shadow. Preserve
    // both surfaces, even though only the shadow is currently bound.
    if(suspended_.Host)
    {
        if(suspended_.colorDirty && map_(suspended_.Host, suspended_.Pitch * 480) == suspended_.Host)
        {
            d3d8::HostBackendReadMainTarget(reinterpret_cast<void*>(static_cast<std::uintptr_t>(suspended_.Host)), suspended_.Pitch);
        }
        suspended_ = {};
    }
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

bool Presentation::Bind(const PgraphSurfaceState& Surface, Address Host, int Width, int Height,
                        bool shadowClear, Address shadowSource, bool atlas)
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
       S.Pitch == Surface.colorPitch && S.Rgb565 == Rgb565 && S.atlas == atlas)
    {
        return true;
    }
    // Dark Alliance clears a separate 512x128 shadow image per actor,
    // then immediately samples it over the same scene. Neither pass needs
    // a guest copy between draws. Keep the scene dirty until the flip.
    if(shadowClear && !suspended_.Host && S.mainTarget && S.Width == 640 && S.Height == 480 &&
       S.Pitch == 2560 && S.Offset && Surface.colorOffset && S.Offset != Surface.colorOffset &&
       Host && Width == 512 && Height == 128 &&
       Surface.colorPitch == 2048 && Surface.format == 0x07090128u &&
       (Host < S.Host ? S.Host - Host >= 2048 * 128 : Host - S.Host >= 2560 * 480) &&
       map_(Host, 2048 * 128) == Host)
    {
        auto* key = reinterpret_cast<void*>(static_cast<std::uintptr_t>(Surface.colorOffset));
        if(d3d8::HostBackendSetRenderTarget(key, Width, Height, nullptr, key))
        {
            shadowOffset_ = 0;
            suspended_ = S;
            S = { Host, Width, Height, Surface.colorPitch, false };
            S.Offset = Surface.colorOffset;
            return true;
        }
    }
    if(suspended_.Host && shadowSource == S.Offset && S.colorDirty &&
       Host == suspended_.Host && Surface.colorOffset == suspended_.Offset &&
       Surface.colorPitch == suspended_.Pitch && Surface.format == 0x128u &&
       Width == suspended_.Width && Height == suspended_.Height &&
       map_(Host, Surface.colorPitch * 480) == Host &&
       d3d8::HostBackendSetRenderTarget(nullptr, Width, Height, nullptr, nullptr))
    {
        shadowOffset_ = S.Offset;
        S = suspended_;
        suspended_ = {};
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
    // A clipped atlas can be as large as the display. Keep the scene
    // intact while filtering its downsampled levels in a separate image.
    void* Key = !atlas && Width == static_cast<int>(W) && Height == static_cast<int>(H)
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
    S.mainTarget = Key == nullptr;
    S.atlas = atlas;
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
