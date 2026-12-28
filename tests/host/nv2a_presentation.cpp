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
unsigned currentWidth = 0;
unsigned currentHeight = 0;
unsigned binds = 0;
unsigned readbacks = 0;
std::uintptr_t key = 0;
unsigned readPitch = 0;
bool readSucceeds = true;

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
    *width = 640;
    *height = 480;
    return true;
}

bool HostBackendSetRenderTarget(void* target, unsigned width, unsigned height, void*, void* texture)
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
    std::puts("NV2A scanout, clip reuse, mirrored clears, target keys and readback passed");
}
