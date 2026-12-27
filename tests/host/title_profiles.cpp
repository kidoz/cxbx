#include "contiguous_alias.h"
#include "runtime_options.h"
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
    constexpr auto dashboard = Resolve(0xFFFE0000u, true);
    static_assert(Resolve(0x55530018u, true) == Profile{ .sharedRam = true, .bakedViewport = true, .nativeGpu = true, .nativeD3D = true, .postProcessScanout = true });
    static_assert(Resolve(0x55530018u, false) == Profile{});
    static_assert(dashboard.sharedRam && dashboard.nativeD3D && dashboard.nativeGpu && dashboard.bakedViewport && dashboard.nativeVblank);
    static_assert(Resolve(0xFFFE0000u, false) == Profile{});
    static_assert(burnout.sharedRam && burnout.contiguousAlias && burnout.nativeVblank && burnout.nativeGpu);
    static_assert(whiteOut.sharedRam && !whiteOut.nativeVblank && whiteOut.whiteOut);
    static_assert(soul.sharedRam && soul.contiguousAlias && soul.bakedViewport && soul.soulCalibur);
    static_assert(Resolve(0x4E4D0003u, false) == Profile{});
    static_assert(underground.nativeD3D && underground.nativeGpu && !underground.contiguousAlias);
    static_assert(Resolve(0x4541005Au, true).nativeDsound);
    static_assert(snk.snk && !snk.nativeD3D && snkD3D.snk && snkD3D.nativeD3D && !snkD3D.nativeGpu);
    constexpr auto truckers = Resolve(0x454D0002u, true);
    static_assert(soul.inlineIrqlReads == 5);
    static_assert(Resolve(0x53450086u, true) == Profile{.sharedRam = true, .singleCpu = true, .inlineIrqlReads = 7});
    static_assert(Resolve(0x53450086u, false) == Profile{});
    static_assert(soul.singleCpu && truckers.singleCpu && truckers.lockableArgbTargets);
    static_assert(!soul.lockableArgbTargets && !Resolve(0x454D0002u, false).lockableArgbTargets);
    static_assert(!burnout.singleCpu && !Resolve(0x454D0002u, false).singleCpu);
    static_assert(Resolve(0, true) == Profile{});
    static_assert(Resolve(0x4541005Bu, false) == Profile{});
    using namespace cxbx::runtime::alias;
    static_assert(!ContainsPhysical(0x03FFFFFF) && ContainsPhysical(0x04000000));
    static_assert(ContainsPhysical(0x07FFFFFF) && !ContainsPhysical(0x08000000));
    static_assert(!ContainsHost(0x83FFFFFF) && ContainsHost(0x84000000));
    static_assert(ContainsHost(0x87FFFFFF) && !ContainsHost(0x88000000));
    static_assert(!ContainsHost(PhysicalBegin) && !ContainsPhysical(HostBegin));
    using cxbx::runtime::ResolveOptions;
    static_assert(ResolveOptions(0x4541005Bu, true, 0).gpu);
    static_assert(!ResolveOptions(0x4541005Bu, true, '0').gpu);
    static_assert(!ResolveOptions(0x4541005Bu, false, 0).gpu);
    static_assert(ResolveOptions(0, false, '1').gpu);
    static_assert(ResolveOptions(0x4E4D0003u, true, 0).logicalSuspend);
    static_assert(!ResolveOptions(0x4E4D0003u, false, 0).logicalSuspend);
    static_assert(!ResolveOptions(0x4E4D0003u, true, 0, '0').logicalSuspend);
    static_assert(ResolveOptions(0, false, 0, '1').logicalSuspend);
}
