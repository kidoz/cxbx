#include "contiguous_alias.h"
#include "runtime_options.h"
#include "soul_calibur_effects.h"
#include "core/title_profiles.h"
#include "core/xbox_memory.h"

using cxbx::titles::Profile;
using cxbx::titles::Resolve;

namespace
{
bool CheckBurnoutCarLayout()
{
    using Ram = cxbx::XboxRamWindow;
    constexpr auto profile = Resolve(0x41430019u, true);
    constexpr Ram window(Ram::Begin, Ram::End - Ram::Begin);
    bool pages[Ram::End / Ram::PageSize]{};
    const auto allocate = [&](std::uint32_t bytes)
    {
        const auto base = window.FindDescending(pages, profile.ContiguousSearchSize(bytes),
                                                Ram::PageSize, profile.contiguousTop,
                                                profile.PreferredContiguousBase(bytes));
        if(base)
            for(auto offset = 0u; offset < bytes; offset += Ram::PageSize)
                pages[(base + offset) / Ram::PageSize] = true;
        return base;
    };

    // The course and streamed track blocks sit above the four car slots.
    if(allocate(0x40000) != 0x03EC0000 || allocate(0x64000) != 0x0381C000 ||
       allocate(0x640000) != 0x03880000)
        return false;
    for(int i = 0; i < 28; ++i)
        if(!allocate(0x20000) || !allocate(0x1C000))
            return false;

    auto top = 0x0318C000u;
    for(int i = 0; i < 4; ++i)
    {
        const auto header = allocate(0xE000);
        const auto payload = allocate(0xF8000);
        if(header + 0xE000 != payload || payload + 0xF8000 != top)
            return false;
        top = header;
    }
    return allocate(0x64000) == 0x02D10000 && allocate(0x5D000) == 0x02877000 &&
           allocate(0x43C000) == 0x028D4000;
}

bool CheckWaterfrontParticles()
{
    using cxbx::runtime::UnresolvedWaterfrontParticle;
    cxbx::d3d8::RawRasterVertex quad[6]{};
    for(auto& vertex : quad)
    {
        vertex.Rhw = 1;
        vertex.Color = 0x80808080;
    }
    quad[1].X = quad[2].X = 40;
    quad[2].Y = quad[5].Y = 47.44f;
    quad[1].Tex[0][0] = quad[2].Tex[0][0] = 0.125f;
    quad[2].Tex[0][1] = quad[5].Tex[0][1] = 0.25f;
    quad[3] = quad[0];
    quad[4] = quad[2];
    if(!UnresolvedWaterfrontParticle(quad, 0, 0) ||
       !UnresolvedWaterfrontParticle(quad, 1, 0x07710C29) ||
       !UnresolvedWaterfrontParticle(quad, 1, 0x08810B29) ||
       UnresolvedWaterfrontParticle(quad, 1, 0x07810F29) ||
       UnresolvedWaterfrontParticle(quad, 0x21, 0x07710C29))
        return false;

    // Ordinary hit sparks use a different cell size. Dust uses a
    // different aspect ratio even when it shares the UV layout.
    quad[1].Tex[0][0] = quad[2].Tex[0][0] = quad[4].Tex[0][0] = 0.25f;
    if(UnresolvedWaterfrontParticle(quad, 1, 0x07710C29))
        return false;
    quad[1].Tex[0][0] = quad[2].Tex[0][0] = quad[4].Tex[0][0] = 0.125f;
    quad[2].Y = quad[4].Y = quad[5].Y = 71.16f;
    return !UnresolvedWaterfrontParticle(quad, 0, 0);
}
} // namespace

int main()
{
    constexpr auto blinx = Resolve(0x4D530013u, true);
    static_assert(blinx.inlineIrqlReads == 7 && blinx.singleCpu);
    static_assert(blinx.sharedOverflow && blinx.batchArrayStrips && blinx.nativeHeap && blinx.mirrorDspState);
    static_assert(!Resolve(0x4D530014u, true).sharedOverflow && !Resolve(0x4D530014u, true).batchArrayStrips);
    static_assert(Resolve(0x4D530051u, true).lowVirtualHeap && !Resolve(0x5655001Fu, true).lowVirtualHeap);
    constexpr auto forza = Resolve(0x4D53006Eu, true);
    static_assert(forza.nativeGpu && forza.nativeD3D && forza.postProcessScanout && forza.paddedScene && forza.nativeVblank);
    static_assert(forza.nativeHeap && forza.lowVirtualHeap && forza.directMapContiguous && forza.contiguousAlias);
    static_assert(forza.nativeDsound && forza.nativeXact && forza.apuVoices && forza.mirrorDspState);
    static_assert(forza.singleCpu && forza.inlineIrqlReads == 12 && forza.streamFlushIrql);
    static_assert(forza.forzaCache && forza.completeDiscReadAhead && forza.contiguousStart == 0x00880000u);
    static_assert(forza.depthClamp && !Resolve(0x4D530014u, true).depthClamp && !Resolve(0x45410047u, true).depthClamp);
    static_assert(Resolve(0x4D53006Eu, false) == Profile{});
    constexpr auto taoFeng = Resolve(0x4D530014u, true);
    static_assert(!taoFeng.nativeXact && !taoFeng.forzaCache);
    static_assert(taoFeng.nativeGpu && taoFeng.nativeD3D && taoFeng.nativeVblank);
    static_assert(taoFeng.nativeDsound && taoFeng.apuVoices && taoFeng.mirrorDspState);
    static_assert(taoFeng.sharedRam && taoFeng.contiguousAlias && taoFeng.nativeHeap);
    static_assert(taoFeng.directMapContiguous && taoFeng.completeDiscReadAhead);
    static_assert(taoFeng.inlineIrqlReads == 8 && taoFeng.streamFlushIrql && taoFeng.singleCpu);
    static_assert(Resolve(0x4D530014u, false) == Profile{});
    constexpr auto darkAlliance = Resolve(0x5655001Au, true);
    static_assert(darkAlliance.transientShadows && !Resolve(0, true).transientShadows);
    static_assert(!darkAlliance.streamFlushIrql && !darkAlliance.completeDiscReadAhead);
    static_assert(darkAlliance.nativeGpu && darkAlliance.nativeD3D && darkAlliance.nativeVblank);
    static_assert(darkAlliance.nativeDsound && darkAlliance.apuVoices && darkAlliance.mirrorDspState);
    static_assert(darkAlliance.sharedRam && darkAlliance.contiguousAlias && darkAlliance.nativeHeap);
    static_assert(darkAlliance.deferGamepadEnumeration && darkAlliance.inlineIrqlReads == 7);
    static_assert(Resolve(0x5655001Au, false) == Profile{});
    constexpr auto darkAlliance2 = Resolve(0x4950000Au, true);
    static_assert(darkAlliance2.sharedRam && darkAlliance2.contiguousAlias && darkAlliance2.nativeHeap);
    static_assert(darkAlliance2.nativeGpu && darkAlliance2.nativeD3D && darkAlliance2.nativeVblank);
    static_assert(darkAlliance2.nativeDsound && darkAlliance2.apuVoices && darkAlliance2.mirrorDspState);
    static_assert(darkAlliance2.streamFlushIrql && darkAlliance2.inlineIrqlReads == 8);
    static_assert(darkAlliance2.deferGamepadEnumeration && !darkAlliance2.transientShadows);
    static_assert(darkAlliance2.deferMovieDecommit && !darkAlliance.deferMovieDecommit);
    static_assert(Resolve(0x4950000Au, false) == Profile{});
    constexpr auto demonStone = Resolve(0x49470074u, true);
    static_assert(demonStone.nativeDsound && demonStone.apuVoices && demonStone.mirrorDspState);
    static_assert(demonStone.nativeD3D && demonStone.nativeGpu && demonStone.nativeVblank);
    static_assert(demonStone.sharedRam && demonStone.contiguousAlias && demonStone.inlineIrqlReads == 5);
    static_assert(Resolve(0x49470074u, false) == Profile{});
    constexpr auto sandsOfTime = Resolve(0x5553001Du, true);
    static_assert(sandsOfTime.nativeGpu && sandsOfTime.nativeD3D && sandsOfTime.nativeVblank);
    static_assert(sandsOfTime.nativeDsound && sandsOfTime.apuVoices && sandsOfTime.mirrorDspState);
    static_assert(sandsOfTime.sharedRam && sandsOfTime.contiguousAlias && sandsOfTime.nativeHeap);
    static_assert(sandsOfTime.inlineIrqlReads == 7 && Resolve(0x5553001Du, false) == Profile{});
    constexpr auto warriorWithin = Resolve(0x5553003Bu, true);
    static_assert(warriorWithin.nativeHeap && warriorWithin.mirrorDspState && warriorWithin.bloomAtlas);
    static_assert(warriorWithin.streamFlushIrql && warriorWithin.inlineIrqlReads == 8);
    constexpr auto darkwatch = Resolve(0x43430016u, true);
    static_assert(darkwatch.nativeD3D && darkwatch.nativeDsound && darkwatch.apuVoices);
    static_assert(darkwatch.nativeHeap && darkwatch.singleCpu && darkwatch.mirrorDspState);
    static_assert(darkwatch.streamFlushIrql && darkwatch.inlineIrqlReads == 12);
    static_assert(Resolve(0x43430016u, false) == Profile{});
    constexpr auto burnout1 = Resolve(0x41430006u, true);
    static_assert(burnout1.nativeD3D && burnout1.nativeDsound && burnout1.nativeHeap && burnout1.singleCpu);
    static_assert(burnout1.streamFlushIrql && burnout1.inlineIrqlReads == 8);
    static_assert(Resolve(0x56550007u, true) == burnout1);
    static_assert(Resolve(0x4253000Au, true) == burnout1);
    static_assert(Resolve(0x45410083u, true) == burnout1);
    static_assert(Resolve(0x52410008u, true) == burnout1);
    constexpr auto turtles = Resolve(0x4B4E001Bu, true);
    static_assert(turtles.deferGamepadEnumeration && turtles.inlineIrqlReads == 7 && !turtles.streamFlushIrql);
    constexpr auto mansion = Resolve(0x544D000Du, true);
    static_assert(mansion.inlineIrqlReads == 24 && !mansion.streamFlushIrql);
    static_assert(Resolve(0x5345002Au, true) == Resolve(0x4D530027u, true));
    static_assert(Resolve(0x55530009u, true) == Resolve(0x4D530027u, true));
    static_assert(Resolve(0x55530058u, true).bloomAtlas && !burnout1.bloomAtlas);
    static_assert(Resolve(0x4D530065u, true).sharedOverflow && !Resolve(0x4D530065u, true).batchArrayStrips);
    static_assert(Resolve(0x534E0001u, true).nativeXact && !burnout1.nativeXact);
    static_assert(Resolve(0x4D570029u, true).deferGamepadEnumeration);
    static_assert(Resolve(0x545100F4u, true).inlineIrqlReads == 22);
    static_assert(Resolve(0x4D530027u, true).inlineIrqlReads == 25);
    static_assert(Resolve(0x41430006u, false) == Profile{});
    constexpr auto moto = Resolve(0x54510016u, true);
    static_assert(moto.pentiumThreeQuery && moto.deferGamepadEnumeration && moto.inlineIrqlReads == 7);
    static_assert(!Resolve(0x54510016u, false).pentiumThreeQuery);
    constexpr auto ssx = Resolve(0x4541003Cu, true);
    static_assert(ssx.sharedRam && ssx.contiguousStart == 0x00880000u && ssx.inlineIrqlReads == 21);
    static_assert(Resolve(0x43430003u, true).inlineIrqlReads == 21);
    constexpr auto ghoulies = Resolve(0x4D530053u, true);
    static_assert(ghoulies.inlineIrqlReads == 10 && ghoulies.nativeSwapNotification && ghoulies.nativeVblank);
    static_assert(!Resolve(0x4D530053u, false).nativeSwapNotification);
    static_assert(Resolve(0x5655000Du, true).inlineIrqlReads == 5);
    constexpr auto crash = Resolve(0x5655001Fu, true);
    static_assert(crash.nativeHeap && crash.singleCpu);
    constexpr auto ultimate = Resolve(0x54430006u, true);
    static_assert(ultimate.singleCpu && ultimate.nativeHeap && ultimate.nativeDsound && ultimate.mirrorDspState && ultimate.inlineIrqlReads == 7);
    static_assert(Resolve(0x53450007u, true).nativeHeap && Resolve(0x4B4E0001u, true).nativeHeap);
    static_assert(Resolve(0x4D530051u, true).directMapContiguous && Resolve(0x4D530051u, true).mirrorDspState);
    if(!CheckWaterfrontParticles() || !CheckBurnoutCarLayout())
        return 1;
    constexpr auto burnout = Resolve(0x4541005Bu, true);
    constexpr auto whiteOut = Resolve(0x4B4E0001u, true);
    constexpr auto soul = Resolve(0x4E4D0003u, true);
    constexpr auto underground = Resolve(0x45410047u, true);
    constexpr auto snk = Resolve(0x534E0004u, true);
    constexpr auto snkD3D = Resolve(0x534E0006u, true);
    constexpr auto dashboard = Resolve(0xFFFE0000u, true);
    static_assert(Resolve(0x494F0003u, true) == Profile{ .sharedRam = true });
    static_assert(Resolve(0x45410076u, true) == Profile{ .sharedRam = true, .nativeD3D = true });
    static_assert(Resolve(0x5454000Eu, true) == Profile{ .sharedRam = true });
    static_assert(Resolve(0x41560001u, true) == Profile{ .sharedRam = true });
    static_assert(Resolve(0x4D4A0012u, true) == Profile{ .sharedRam = true, .nativeGpu = true, .nativeD3D = true });
    static_assert(Resolve(0x534E0008u, true) == Profile{ .nativeGpu = true, .nativeD3D = true });
    constexpr auto enclave = Resolve(0x5655000Eu, true);
    static_assert(enclave.nativeHeap && enclave.nativeGpu && enclave.nativeD3D && enclave.sharedRam);
    static_assert(enclave.nativeDsound && enclave.inlineIrqlReads == 7 && !enclave.streamFlushIrql);
    static_assert(Resolve(0x5655000Eu, false) == Profile{});
    constexpr auto alien = Resolve(0x5A440004u, true);
    static_assert(alien.nativeXact && alien.nativeDsound && alien.inlineIrqlReads == 12 && alien.streamFlushIrql);
    static_assert(Resolve(0x43430007u, true).nativeDsound && !Resolve(0x43430007u, true).nativeXact);
    static_assert(Resolve(0x45530006u, true).inlineIrqlReads == 5);
    static_assert(Resolve(0x54410001u, true).inlineIrqlReads == 7);
    static_assert(Resolve(0x45410015u, true).inlineIrqlReads == 6);
    static_assert(Resolve(0x5443000Au, true).fixedHeapBytes == 0x00CB3000u);
    static_assert(Resolve(0x5443000Au, false).fixedHeapBytes == 0);
    static_assert(Resolve(0x5443000Au, true).contiguousEnd == 0x03800000u);
    static_assert(Resolve(0x5443000Au, false).contiguousEnd == cxbx::XboxRamWindow::End);
    static_assert(Resolve(0x54540019u, true) == Profile{ .sharedRam = true });
    static_assert(Resolve(0x494F0003u, false) == Profile{});
    static_assert(Resolve(0x55530018u, true) == Profile{ .sharedRam = true, .bakedViewport = true, .nativeGpu = true, .nativeD3D = true, .postProcessScanout = true });
    static_assert(Resolve(0x55530018u, false) == Profile{});
    static_assert(dashboard.sharedRam && dashboard.nativeD3D && dashboard.nativeGpu && dashboard.bakedViewport && dashboard.nativeVblank);
    static_assert(Resolve(0xFFFE0000u, false) == Profile{});
    static_assert(burnout.sharedRam && burnout.contiguousAlias && burnout.nativeVblank && burnout.nativeGpu);
    static_assert(whiteOut.sharedRam && !whiteOut.nativeVblank && whiteOut.whiteOut);
    static_assert(soul.sharedRam && soul.contiguousAlias && soul.bakedViewport && soul.soulCalibur);
    static_assert(soul.apuVoices);
    constexpr auto jsrf = cxbx::titles::Resolve(0x5345000Au, true);
    static_assert(jsrf.apuVoices && !jsrf.nativeD3D);
    static_assert(!cxbx::titles::Resolve(0x5345000Au, false).apuVoices);
    static_assert(Resolve(0x4E4D0003u, false) == Profile{});
    static_assert(underground.nativeD3D && underground.nativeGpu && !underground.contiguousAlias);
    constexpr auto underground2 = Resolve(0x4541005Au, true);
    static_assert(underground2.nativeDsound && underground2.nativeDsoundTeardown && underground2.nativeD3D);
    static_assert(underground2.preserveRaceSurface && !underground.preserveRaceSurface);
    static_assert(!underground.nativeDsoundTeardown && !underground.suballocatedRing);
    static_assert(Resolve(0x4D530051u, true).suballocatedRing);
    static_assert(Resolve(0x4D530051u, true).skipBloomComposite && !Resolve(0x54430006u, true).skipBloomComposite);
    static_assert(Resolve(0x54430004u, true).contiguousStart == 0x02540000u);
    static_assert(Resolve(0x54430004u, false) == Profile{});
    static_assert(Resolve(0x49470013u, true).deferGamepadEnumeration);
    static_assert(Resolve(0x4541007Bu, true).inlineIrqlReads == 7);
    static_assert(Resolve(0x53450087u, true).inlineIrqlReads == 7);
    constexpr auto burnout2 = Resolve(0x41430019u, true);
    static_assert(burnout2.sharedRam && burnout2.streamFlushIrql && burnout2.inlineIrqlReads == 12);
    static_assert(Resolve(0x41430019u, false) == Profile{});
    static_assert(burnout2.nativeD3D && burnout2.nativeDsound && burnout2.nativeXact);
    static_assert(burnout2.contiguousAlias && burnout2.contiguousTop == 0x03F00000u);
    static_assert(burnout2.PreferredContiguousBase(0x64000) == 0x0381C000u);
    static_assert(burnout2.PreferredContiguousBase(0x5D000) == 0x02877000u);
    static_assert(burnout2.PreferredContiguousBase(0x200000) == 0);
    static_assert(burnout2.ContiguousSearchSize(0xF8000) == 0xF8000);
    static_assert(burnout.ContiguousSearchSize(0xE000) == 0xE000);
    static_assert(Resolve(0, true).PreferredContiguousBase(0x64000) == 0);
    constexpr auto vanHelsing = Resolve(0x56550029u, true);
    static_assert(vanHelsing.retainLevelUntilBind && vanHelsing.guestAdpcmLocks);
    static_assert(Resolve(0x56550029u, false) == Profile{});
    static_assert(!burnout2.retainLevelUntilBind && !burnout2.guestAdpcmLocks);
    constexpr auto genma = Resolve(0x43430001u, true);
    static_assert(genma.contiguousAlias && !genma.sharedOverflow);
    static_assert(genma.nativeD3D && genma.nativeGpu && !genma.nativeDsound);
    static_assert(genma.sharedRam && genma.deferGamepadEnumeration && genma.earlyFlipQueue && !genma.waitForDiscApc);
    static_assert(Resolve(0x43430001u, false) == Profile{});
    constexpr auto silentHill = Resolve(0x4B4E0004u, true);
    static_assert(silentHill.earlyFlipQueue && silentHill.waitForDiscApc && silentHill.inlineIrqlReads == 21);
    static_assert(!underground2.earlyFlipQueue && !underground2.deferGamepadEnumeration);
    static_assert(snkD3D.singleCpu && !snk.singleCpu);
    constexpr std::uint32_t nativeTitles[] = {
        0x5553003Bu, 0x4D530013u, 0x454D0002u, 0x4D530051u, 0x5655001Fu, 0x49470013u, 0x54430004u,
        0x4541007Bu, 0x4541005Au, 0x53450007u, 0x4B4E0004u, 0x53450087u, 0x4253000Au, 0x45410083u,
        0x4B4E001Bu, 0x52410008u, 0x5345002Au, 0x544D000Du, 0x55530009u
    };
    for(const auto title : nativeTitles)
    {
        const auto profile = Resolve(title, true);
        if(!profile.sharedRam || !profile.contiguousAlias || !profile.nativeD3D ||
           !profile.nativeGpu || !profile.nativeVblank || !profile.nativeDsound ||
           !profile.apuVoices || Resolve(title, false) != Profile{})
        {
            return 1;
        }
    }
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
