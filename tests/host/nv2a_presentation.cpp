// Link the production presentation code to a recording backend. Guest
// addresses are opaque identifiers here, never dereferenced by the backend.
#include "nv2a_presentation.h"
#include "nv2a_sampler.h"
#include "host_backend.h"

#include <cstdint>
#include <cstdio>

namespace
{
using Address = cxbx::nv2a::Presentation::Address;
constexpr Address base = 0x10000;
constexpr Address scene = 0x1000000;
constexpr unsigned pitch = 640 * 4;
constexpr unsigned bytes = pitch * 480;
unsigned mainWidth = 640;
unsigned currentWidth = 0;
unsigned currentHeight = 0;
unsigned binds = 0;
unsigned readbacks = 0;
std::uintptr_t key = 0;
unsigned readPitch = 0;
bool readSucceeds = true;

constexpr bool TestAaClipHeight()
{
    using cxbx::nv2a::AaColorSurface;
    AaColorSurface target{};
    target.Track({ base, base, 5120, 640, 480, 1, 7, true });
    target.Track({ base, base, 5120, 640, 464, 1, 7, true });
    target.Track({ base, base, 5120, 640, 128, 1, 7, true });
    if(target.Height != 480)
    {
        return false;
    }
    target.Track({ base, base, 5120, 640, 128, 1, 8, true });
    if(target.Height != 128)
    {
        return false;
    }
    target.Track({ base, base, 5120, 640, 464, 1, 8, true });
    target.Track({ scene, scene, 5120, 640, 64, 1, 8, true });
    return target.Height == 64 && target.Address == scene;
}
static_assert(TestAaClipHeight());

Address Map(Address host, Address size)
{
    if(host == scene && size <= 4 * bytes)
    {
        return host;
    }
    return host >= base && size <= bytes && host - base <= bytes - size ? host : 0;
}

Address Block(Address host, Address* size)
{
    *size = bytes;
    return Map(host, 1) ? base : 0;
}
} // namespace

namespace cxbx::d3d8
{
bool HostBackendTargetSize(unsigned* width, unsigned* height)
{
    *width = mainWidth;
    *height = 480;
    return true;
}

bool HostBackendSetRenderTarget(void* target, unsigned width, unsigned height, void*, void* texture, bool)
{
    ++binds;
    key = reinterpret_cast<std::uintptr_t>(target);
    currentWidth = width;
    currentHeight = height;
    return texture == target;
}

bool HostBackendCurrentTargetSize(unsigned* width, unsigned* height)
{
    *width = currentWidth;
    *height = currentHeight;
    return true;
}

bool HostBackendReadFrame(void*, unsigned stride)
{
    ++readbacks;
    readPitch = stride;
    return readSucceeds;
}

bool HostBackendReadMainTarget(void* dst, unsigned stride)
{
    return HostBackendReadFrame(dst, stride);
}
} // namespace cxbx::d3d8

int main()
{
    using namespace cxbx::nv2a;
    constexpr float x[] = { 0, 2560, 0 }, y[] = { 0, 0, 1920 }, w[] = { 1, 1, 1 };
    constexpr float u[] = { 0, 5120, 0 }, perspective[] = { 1, 1, 2 };
    static_assert(IsAa1DisplayTriangle(x, y, w, u, y));
    static_assert(!IsAa1DisplayTriangle(x, y, perspective, u, y));
    static_assert(!IsAa1DisplayTriangle(x, y, w, x, y));
    SamplerSlot slot;
    unsigned char guest[] = { 7 };
    slot.linearPixels.resize(8);
    slot.value.Pixels = slot.linearPixels.data();
    slot.value.UsesLinearStorage = true;
    slot.value.Source = guest;
    slot.valid = true;
    slot.Invalidate();
    if(slot.valid || slot.value.Pixels || slot.value.Source || guest[0] != 7 || slot.linearPixels.size() != 8)
        return 21;
    slot.value.Pixels = new unsigned long[4];
    slot.value.OwnsSource = true;
    slot.value.Source = new unsigned char[8];
    slot.Invalidate();
    slot.Invalidate();
    const auto rgb = Scanout(1280, 0, 640 * 480 * 2, 0x11);
    if(!rgb.rgb565 || rgb.width != 640 || rgb.height != 480 || Scanout(1281, 0, 0, 0x11).width)
        return 1;
    const auto fallback = Scanout(0, 0, 0);
    if(fallback.width != 640 || fallback.pitch != pitch || fallback.height != 480 ||
       Scanout(3, 0, bytes).width || Scanout(4097 * 4, 0, bytes).width ||
       Scanout(pitch, 0, bytes / 2).height != 240 || Scanout(pitch, 3000, bytes).height != 2048)
    {
        return 1;
    }
    // Burnout 2 finishes its menu with a 26-line clip on alternating buffers.
    if(Scanout(pitch, 26, 2 * bytes, 0x12, 0, 480).height != 480 ||
       Scanout(pitch, 26, 2 * bytes, 0x12, bytes, 480).height != 480 ||
       Scanout(pitch, 26, 2 * bytes, 0x12, pitch, 480).height != 26 ||
       Scanout(pitch, 26, bytes / 2, 0x12, 0, 480).height != 26)
        return 40;
    PgraphSurfaceState surface{};
    surface.colorPitch = pitch;
    surface.colorOffset = base;
    surface.format = 8;
    Presentation presenter(Map, Block);
    if(!presenter.Bind(surface, base, 640, 464) || key || currentHeight != 480 ||
       presenter.Bind(surface, base, 640, 0) || presenter.Bind(surface, base, 640, -1) ||
       !presenter.Bind(surface, base, 640, 300) || binds != 1)
    {
        return 2;
    }
    presenter.MarkMirroredClear(640, 480);
    presenter.Flush();
    if(readbacks || presenter.Host() || !presenter.Bind(surface, base, 640, 480))
    {
        return 3;
    }
    presenter.MarkMirroredClear(640, 480);
    presenter.MarkDraw(0xFu);
    presenter.MarkMirroredClear(640, 300);
    surface.colorPitch = 320 * 4;
    surface.colorOffset = 0x4000000;
    if(!presenter.Bind(surface, base, 320, 240) || key != surface.colorOffset ||
       readbacks != 1 || readPitch != pitch)
    {
        return 4;
    }
    presenter.MarkDraw(1);
    presenter.Flush();
    if(readbacks != 2 || readPitch != 1280 || presenter.Bind(surface, base + bytes, 320, 240))
    {
        return 5;
    }
    // Binding, depth-only writes and a completely mirrored color clear
    // must all preserve guest RAM without a GPU round trip.
    if(!presenter.Bind(surface, base, 320, 240))
        return 6;
    presenter.MarkDraw(0);
    presenter.Flush();
    if(readbacks != 2 || !presenter.Bind(surface, base, 320, 240))
        return 7;
    presenter.MarkDraw(15);
    presenter.MarkMirroredClear(320, 240);
    presenter.MarkDraw(0);
    presenter.Flush();
    if(readbacks != 2)
        return 8;
    // A full scanout overwrite makes the prior guest copy redundant.
    // A partial overwrite or a different surface must still flush it.
    if(!presenter.Bind(surface, base, 320, 240))
    {
        return 9;
    }
    presenter.MarkDraw(15);
    presenter.FlushBeforeOverwrite(base, 1280 * 240);
    if(readbacks != 2 || presenter.Host() || !presenter.Bind(surface, base, 320, 240))
    {
        return 10;
    }
    presenter.MarkDraw(15);
    presenter.FlushBeforeOverwrite(base, 1280 * 240 - 1);
    if(readbacks != 3 || !presenter.Bind(surface, base, 320, 240))
    {
        return 11;
    }
    presenter.MarkDraw(15);
    presenter.FlushBeforeOverwrite(base + 4, bytes);
    if(readbacks != 4 || presenter.Host())
    {
        return 12;
    }
    // The dashboard resolves a full 2x2 scene. Keep irregular oversized
    // targets and unsupported storage layouts on the software path.
    surface.colorPitch = 2 * pitch;
    surface.colorOffset = scene;
    if(presenter.Bind(surface, scene, 1280, 959) ||
       presenter.Bind(surface, base, 1280, 960) ||
       !presenter.Bind(surface, scene, 1280, 960) || key != scene ||
       currentWidth != 1280 || currentHeight != 960)
    {
        return 13;
    }
    presenter.MarkDraw(15);
    presenter.Flush();
    if(!presenter.HasScene(scene, 1280, 960) || presenter.HasScene(base, 1280, 960) ||
       presenter.HasScene(scene, 1280, 480))
        return 15;
    surface.format = 3;
    surface.colorPitch = pitch;
    if(readbacks != 5 || readPitch != 2 * pitch || presenter.Bind(surface, scene, 1280, 960))
    {
        return 14;
    }
    surface.format = 0x1124;
    surface.colorPitch = 5120;
    if(!presenter.Bind(surface, scene, 640, 480))
        return 16;
    presenter.MarkDraw(15);
    presenter.Flush();
    presenter.RememberResolve(scene, base);
    if(!presenter.TakeResolve(scene, base) || presenter.TakeResolve(scene, base))
        return 17;
    if(!presenter.Bind(surface, scene, 640, 480))
        return 22;
    presenter.MarkDraw(15);
    presenter.Flush();
    presenter.RememberResolve(scene, base);
    if(presenter.TakeResolve(scene, base + 4) || presenter.TakeResolve(scene, base))
        return 18;
    std::vector<Address> aa(1280 * 480), output(640 * 480);
    aa[640] = 123;
    if(!MatchesResolvedRows(aa.data(), output.data()))
        return 19;
    aa[1280 * 479 + 639] = 456;
    if(MatchesResolvedRows(aa.data(), output.data()))
        return 20;
    // Two stages sampling the current attachment need the same fresh
    // pixels. A later draw must make that snapshot stale again.
    const unsigned before = readbacks;
    if(!presenter.Bind(surface, scene, 640, 480))
    {
        return 23;
    }
    presenter.MarkDraw(15);
    if(presenter.SnapshotForSampling(base) || readbacks != before ||
       !presenter.SnapshotForSampling(scene) || !presenter.SnapshotForSampling(scene) ||
       presenter.Host() != scene || readbacks != before + 1)
    {
        return 24;
    }
    presenter.MarkDraw(1);
    readSucceeds = false;
    if(presenter.SnapshotForSampling(scene) || readbacks != before + 2)
    {
        return 25;
    }
    // A failed copy must leave the color dirty for the next sample.
    readSucceeds = true;
    if(!presenter.SnapshotForSampling(scene) || readbacks != before + 3)
    {
        return 26;
    }
    presenter.Flush();
    if(readbacks != before + 3 || presenter.SnapshotForSampling(scene))
    {
        return 27;
    }
    // Alternate scene and shadow targets without a round trip through
    // guest RAM. The scene must remain dirty through every switch.
    PgraphSurfaceState mainSurface{};
    mainSurface.colorOffset = base;
    mainSurface.colorPitch = pitch;
    mainSurface.format = 0x128;
    PgraphSurfaceState shadow{};
    shadow.colorOffset = scene;
    shadow.colorPitch = 2048;
    shadow.format = 0x07090128;
    const unsigned start = readbacks;
    if(!presenter.Bind(mainSurface, base, 640, 480))
        return 28;
    presenter.MarkDraw(15);
    for(unsigned pass = 0; pass < 6; ++pass)
    {
        if(!presenter.Bind(shadow, scene, 512, 128, true) || key != scene || presenter.HasShadow(scene))
            return 29;
        presenter.MarkDraw(15);
        if(!presenter.Bind(mainSurface, base, 640, 480, false, scene) || key ||
           !presenter.HasShadow(scene) || presenter.HasShadow(base) || readbacks != start)
            return 30;
    }
    presenter.Flush();
    if(readbacks != start + 1 || readPitch != pitch || presenter.HasShadow(scene))
        return 31;

    // A different texture cannot consume the shadow. Both outstanding
    // writes must be published before the next scene starts.
    if(!presenter.Bind(mainSurface, base, 640, 480))
        return 32;
    presenter.MarkDraw(15);
    if(!presenter.Bind(shadow, scene, 512, 128, true))
        return 33;
    presenter.MarkDraw(15);
    if(!presenter.Bind(mainSurface, base, 640, 480, false, scene + 4) ||
       presenter.HasShadow(scene) || readbacks != start + 3 || readPitch != 2048)
        return 34;
    // A 640x480 texture is not the main image on a wider display.
    presenter.Flush();
    mainWidth = 800;
    if(!presenter.Bind(mainSurface, base, 640, 480) || key != base)
        return 35;
    presenter.MarkDraw(15);
    if(!presenter.Bind(shadow, scene, 512, 128, true) || readbacks != start + 4)
        return 36;
    presenter.MarkDraw(15);
    if(!presenter.Bind(mainSurface, base, 640, 480, false, scene) || key != base ||
       presenter.HasShadow(scene) || readbacks != start + 5)
        return 37;
    // A clipped atlas with scanout pitch needs a distinct image. Reads
    // from a later row must see earlier writes within the same binding.
    presenter.Flush();
    mainWidth = 640;
    if(!presenter.Bind(mainSurface, base, 640, 240, false, 0, true) || key != base || currentHeight != 480)
    {
        return 38;
    }
    const auto snapshots = readbacks;
    presenter.MarkDraw(15);
    if(presenter.SnapshotForSampling(base - 4) || presenter.SnapshotForSampling(base + bytes) ||
       !presenter.SnapshotForSampling(base + 240 * pitch) || !presenter.SnapshotForSampling(base + 360 * pitch) ||
       readbacks != snapshots + 1)
    {
        return 39;
    }
    presenter.MarkDraw(15);
    readSucceeds = false;
    if(!presenter.PrepareBlitSource(base - 4) || !presenter.PrepareBlitSource(base + bytes) ||
       readbacks != snapshots + 1 || presenter.PrepareBlitSource(base + pitch) || readbacks != snapshots + 2)
    {
        return 41;
    }
    readSucceeds = true;
    if(!presenter.PrepareBlitSource(base) || !presenter.PrepareBlitSource(base + pitch) ||
       readbacks != snapshots + 3 || presenter.Host() != base)
    {
        return 42;
    }
    std::puts("NV2A scanout, clip reuse, mirrored clears, target keys and readback passed");
}
