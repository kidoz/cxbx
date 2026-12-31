#pragma once

#include "hw/nv2a_pgraph_surface.h"
#include <chrono>
#include <cstring>
#include <cstdint>
#include <vector>
#include <type_traits>

namespace cxbx::nv2a
{
// The XDK stretches the double-pitch source across one fullscreen
// triangle. A partial quad or a perspective draw still needs rendering.
[[nodiscard]] constexpr bool IsAa1DisplayTriangle(const float* x, const float* y, const float* w,
                                                  const float* u, const float* v)
{
    return x[0] == 0 && y[0] == 0 && x[1] == 2560 && y[1] == 0 && x[2] == 0 && y[2] == 1920 &&
           u[0] == 0 && v[0] == 0 && u[1] == 5120 && v[2] == 1920 && u[2] == 0 && v[1] == 0 &&
           w[0] == 1 && w[1] == 1 && w[2] == 1;
}

// Keep the Win32 ULONG callback ABI and a four-byte stride on LP64 hosts.
using GuestWord = std::conditional_t<sizeof(unsigned long) == 4, unsigned long, std::uint32_t>;

struct AaColorSurface
{
    GuestWord Address, Host, Pitch, Width, Height, Mode, Frame;
    bool Valid;

    // Clip rectangles describe individual draws. A final HUD pass can
    // cover fewer rows than the scene that will be resolved at the flip.
    constexpr void Track(AaColorSurface next)
    {
        if(Valid && Frame == next.Frame && Address == next.Address && Host == next.Host &&
           Pitch == next.Pitch && Width == next.Width && Mode == next.Mode && Height > next.Height)
        {
            next.Height = Height;
        }
        *this = next;
    }
};

// Only the first half of each double-pitch AA1 row contains color.
inline bool MatchesResolvedRows(const GuestWord* source, const GuestWord* destination)
{
    for(unsigned row = 0; row < 480; ++row)
    {
        if(std::memcmp(source + row * 1280, destination + row * 640, 2560))
            return false;
    }
    return true;
}

struct ScanoutGeometry
{
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t pitch;
    bool rgb565;
};

[[nodiscard]] ScanoutGeometry Scanout(std::uint32_t pitch, std::uint32_t clipHeight, std::uint32_t allocationBytes, std::uint32_t format = 0,
                                      std::uint32_t offset = 0, std::uint32_t displayHeight = 0);

// Single owner on the synchronous PFIFO path. The runtime supplies the two
// address queries. Only the guest offset is used as the backend texture key.
class Presentation
{
  public:
    using Address = GuestWord;
    using MapSpan = Address (*)(Address, Address);
    using BlockBase = Address (*)(Address, Address*);

    Presentation(MapSpan map, BlockBase block) : map_(map), block_(block) {}
    bool Bind(const PgraphSurfaceState& surface, Address host, int width, int height,
              bool shadowClear = false, Address shadowSource = 0, bool atlas = false);
    [[nodiscard]] bool HasShadow(Address offset) const { return offset && offset == shadowOffset_; }
    [[nodiscard]] bool SnapshotForSampling(Address offset);
    [[nodiscard]] bool PrepareBlitSource(Address host);
    void Flush();
    void FlushBeforeOverwrite(Address destination, Address bytes);
    void WaitForFlip();
    // A logical-resolution AA1 scene and the scanout share the main
    // renderer image. Only the first draw following that resolve may
    // reuse its existing guest copy.
    void RememberResolve(Address source, Address destination);
    [[nodiscard]] bool TakeResolve(Address source, Address destination);
    void MarkDraw(unsigned colorMask)
    {
        if(colorMask & 15u)
            target_.colorDirty = true;
    }
    void MarkMirroredClear(int width, int height)
    {
        if(width == target_.Width && height == target_.Height)
            target_.colorDirty = false;
    }
    [[nodiscard]] Address Host() const { return target_.Host; }
    [[nodiscard]] bool HasScene(Address offset, int width, int height) const
    {
        const auto& scene = target_.Host ? target_ : previous_;
        return offset && scene.Offset == offset && scene.colorDirty && !scene.Rgb565 &&
               scene.Width == width && scene.Height == height && scene.Pitch == unsigned(width) * 4;
    }

  private:
    [[nodiscard]] bool EnsureColorReadable();
    [[nodiscard]] bool ReadBack();
    struct Target
    {
        Address Host;
        int Width;
        int Height;
        Address Pitch;
        bool Rgb565;
        bool colorDirty = false;
        Address Offset = 0;
        bool mirrored = false;
        bool mainTarget = false;
        bool atlas = false;
    };
    Address resolvedSource_ = 0;
    Address resolvedDestination_ = 0;
    Target previous_{};
    Target suspended_{};
    Address shadowOffset_ = 0;
    Target target_{};
    MapSpan map_;
    BlockBase block_;
    std::vector<std::uint32_t> pixels_;
    std::chrono::steady_clock::time_point next_{};
};
} // namespace cxbx::nv2a
