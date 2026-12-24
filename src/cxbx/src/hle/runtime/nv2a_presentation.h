#pragma once

#include "hw/nv2a_pgraph_surface.h"
#include <chrono>
#include <cstdint>
#include <vector>

namespace cxbx::nv2a
{
struct ScanoutGeometry
{
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t pitch;
};

[[nodiscard]] ScanoutGeometry Scanout(std::uint32_t pitch, std::uint32_t clipHeight, std::uint32_t allocationBytes);

// Single owner on the synchronous PFIFO path. The runtime supplies the two
// address queries. Only the guest offset is used as the backend texture key.
class Presentation
{
  public:
    using Address = unsigned long; // Win32 ULONG, including on the x64 host tests
    using MapSpan = Address (*)(Address, Address);
    using BlockBase = Address (*)(Address, Address*);

    Presentation(MapSpan map, BlockBase block) : map_(map), block_(block) {}
    bool Bind(const PgraphSurfaceState& surface, Address host, int width, int height);
    void Flush();
    void FlushBeforeOverwrite(Address destination, Address bytes);
    void WaitForFlip();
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
    struct Target
    {
        Address Host;
        int Width;
        int Height;
        Address Pitch;
        bool Rgb565;
        bool colorDirty = false;
        Address Offset = 0;
    };
    Target previous_{};
    Target target_{};
    MapSpan map_;
    BlockBase block_;
    std::vector<std::uint32_t> pixels_;
    std::chrono::steady_clock::time_point next_{};
};
} // namespace cxbx::nv2a
