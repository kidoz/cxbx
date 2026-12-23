#include "core/title_profiles.h"

using cxbx::titles::Profile;
using cxbx::titles::Resolve;

int main()
{
    constexpr auto burnout = Resolve(0x4541005Bu, true);
    constexpr auto whiteOut = Resolve(0x4B4E0001u, true);
    constexpr auto soul = Resolve(0x4E4D0003u, true);
    constexpr auto underground = Resolve(0x45410047u, true);
    constexpr auto snk = Resolve(0x534E0004u, true);
    constexpr auto snkD3D = Resolve(0x534E0006u, true);
    static_assert(burnout.sharedRam && burnout.contiguousAlias && burnout.nativeVblank && burnout.nativeGpu);
    static_assert(whiteOut.sharedRam && !whiteOut.nativeVblank && whiteOut.whiteOut);
    static_assert(!soul.sharedRam && soul.contiguousAlias && soul.bakedViewport && soul.soulCalibur);
    static_assert(underground.nativeD3D && underground.nativeGpu && !underground.contiguousAlias);
    static_assert(snk.snk && !snk.nativeD3D && snkD3D.snk && snkD3D.nativeD3D && !snkD3D.nativeGpu);
    static_assert(Resolve(0, true) == Profile{});
    static_assert(Resolve(0x4541005Bu, false) == Profile{});
}
