#pragma once

#include <cstdint>

namespace cxbx::titles
{

// The launcher installs shared RAM before the runtime can start. The
// runtime's extra contiguous allocation window is a separate capability.
struct Profile
{
    bool sharedRam = false;
    bool contiguousAlias = false;
    bool bakedViewport = false;
    bool nativeVblank = false;
    bool nativeGpu = false;
    bool nativeD3D = false;
    bool postProcessScanout = false;
    bool transientShadows = false;
    bool depthClamp = false;
    bool paddedScene = false;
    bool snk = false;
    bool soulCalibur = false;
    bool whiteOut = false;
    bool pentiumThreeQuery = false;
    bool nativeHeap = false;
    bool mirrorDspState = false;
    bool deferGamepadEnumeration = false;
    bool nativeDsoundTeardown = false;
    bool deferMovieDecommit = false;
    bool preserveRaceSurface = false;
    bool skipBloomComposite = false;
    bool suballocatedRing = false;
    bool directMapContiguous = false;
    bool lowVirtualHeap = false;
    bool earlyFlipQueue = false;
    bool nativeSwapNotification = false;
    bool waitForDiscApc = false;
    bool completeDiscReadAhead = false;
    bool forzaCache = false;
    bool singleCpu = false;
    bool lockableArgbTargets = false;
    bool streamFlushIrql = false;
    std::uint8_t inlineIrqlReads = 0;
    bool nativeDsound = false;
    bool nativeXact = false;
    bool apuVoices = false;
    std::uint32_t contiguousStart = 0x01000000u;
    constexpr bool operator==(const Profile&) const = default;
};

[[nodiscard]] constexpr Profile Resolve(std::uint32_t id, bool enabled) noexcept
{
    if(!enabled)
    {
        return {};
    }
    const bool snk = id == 0x534E0004u || id == 0x534E0006u;
    const bool soulCalibur = id == 0x4E4D0003u;
    const bool whiteOut = id == 0x4B4E0001u;
    const bool truckers = id == 0x454D0002u;
    const bool burnout3 = id == 0x4541005Bu;
    // Shadow the Hedgehog reads disc data directly into the physical RAM
    // view. Host file I/O needs mapped pages even when D3D runs through HLE.
    const bool shadow = id == 0x53450086u;
    // Beyond Good & Evil fills native D3D vertex buffers through the
    // physical RAM view, including direct x87 stores.
    const bool beyond = id == 0x55530018u;
    // The dashboard builds meshes directly in physical RAM. Its native
    // D3DX release path must own the buffers created by the D3D library.
    const bool dashboard = id == 0xFFFE0000u;
    const bool darkAlliance = id == 0x5655001Au;
    // Dark Alliance II writes Kelvin methods directly after creating
    // shaders. The guest D3D library must own the device and push ring.
    const bool darkAlliance2 = id == 0x4950000Au;
    const bool demonStone = id == 0x49470074u;
    const bool dino = id == 0x43430003u;
    const bool ghoulies = id == 0x4D530053u;
    const bool moto = id == 0x54510016u;
    const bool sandsOfTime = id == 0x5553001Du;
    const bool ssx = id == 0x4541003Cu;
    const bool thing = id == 0x5655000Du;
    const bool taoFeng = id == 0x4D530014u;
    const bool forza = id == 0x4D53006Eu;
    const bool nativeGames = forza || taoFeng || darkAlliance || darkAlliance2 || demonStone ||
                             dino || ghoulies || moto || sandsOfTime || ssx || thing;
    const bool conker = id == 0x4D530051u;
    const bool crashNitroKart = id == 0x5655001Fu;
    const bool heroes = id == 0x49470013u;
    const bool ultimate = id == 0x54430006u;
    const bool fatalFrame = id == 0x54430004u;
    const bool mostWanted = id == 0x4541007Bu;
    const bool underground2 = id == 0x4541005Au;
    const bool panzer = id == 0x53450007u;
    const bool silentHill2 = id == 0x4B4E0004u;
    const bool sonicRiders = id == 0x53450087u;
    // Keep resources and voice objects with the guest libraries that
    // created them. These titles submit directly to both GPU and APU.
    const bool nativeRetail = nativeGames || truckers || conker || ultimate || crashNitroKart || heroes || fatalFrame ||
                              mostWanted || underground2 || panzer || silentHill2 || sonicRiders;
    const bool fiveIrqlReads = soulCalibur || thing || demonStone;
    const bool sevenIrqlReads = darkAlliance || moto || shadow || mostWanted || sonicRiders || crashNitroKart ||
                                underground2 || heroes || panzer || sandsOfTime || ultimate;
    const std::uint8_t irqlReads = fiveIrqlReads ? 5 : (conker || ghoulies)       ? 10
                                                   : forza                        ? 12
                                                   : (taoFeng || darkAlliance2)   ? 8
                                                   : sevenIrqlReads               ? 7
                                                   : (silentHill2 || dino || ssx) ? 21
                                                                                  : 0;
    const bool alias = whiteOut || burnout3 || soulCalibur || nativeRetail;
    // Underground submits commands through native CDevice::KickOff.
    const bool gpu = alias || id == 0x45410047u || dashboard || beyond;
    return {
        // Soul Calibur II's movie decoder writes directly to the physical
        // view of low RAM using MMX stores. It also needs the extra arena.
        .sharedRam = alias || shadow || dashboard || beyond,
        .contiguousAlias = alias,
        // The dashboard overlays and Beyond Good & Evil's scene matrices
        // already include pixel scaling. Kelvin retains the viewport scale
        // from the preceding vertex program.
        .bakedViewport = alias || dashboard || beyond,
        .nativeVblank = burnout3 || dashboard || nativeRetail,
        .nativeGpu = gpu,
        .nativeD3D = gpu || id == 0x534E0006u,
        .postProcessScanout = beyond || forza,
        .transientShadows = darkAlliance,
        .depthClamp = forza,
        .paddedScene = forza,
        .snk = snk,
        .soulCalibur = soulCalibur,
        .whiteOut = whiteOut,
        .pentiumThreeQuery = moto,
        // These XAPI builds destroy heaps through the guest RTL. The
        // guest walks the heap's segment and virtual allocation lists.
        .nativeHeap = nativeGames || whiteOut || panzer || ultimate || crashNitroKart,
        .mirrorDspState = nativeGames || conker || ultimate,
        // Dark Alliance opens the pad on insertion. Reporting it as already
        // connected at XInitDevices leaves the movie and menus without input.
        .deferGamepadEnumeration = darkAlliance || darkAlliance2 || moto || heroes,
        .nativeDsoundTeardown = underground2,
        .deferMovieDecommit = darkAlliance2,
        .preserveRaceSurface = underground2,
        .skipBloomComposite = conker,
        .suballocatedRing = conker,
        .directMapContiguous = conker || forza || taoFeng,
        // Forza indexes a page bitmap with a signed address shift.
        .lowVirtualHeap = conker || forza,
        .earlyFlipQueue = silentHill2,
        .nativeSwapNotification = ghoulies,
        .waitForDiscApc = silentHill2,
        .completeDiscReadAhead = taoFeng || forza,
        .forzaCache = forza,
        .singleCpu = forza || taoFeng || ssx || thing || moto || soulCalibur || truckers || shadow || crashNitroKart || conker || ultimate || id == 0x534E0006u,
        .lockableArgbTargets = truckers,
        .streamFlushIrql = taoFeng || forza || darkAlliance2,
        .inlineIrqlReads = irqlReads,
        .nativeDsound = nativeRetail,
        .nativeXact = forza,
        .apuVoices = soulCalibur || id == 0x5345000Au || nativeRetail,
        // Fatal Frame reserves 0x01000000..0x0253A000 for its own data.
        // SSX 3 needs room below 64 MiB for its 44.5 MiB course heap and GPU buffers.
        .contiguousStart = fatalFrame ? 0x02540000u : (ssx || forza) ? 0x00880000u
                                                          : 0x01000000u,
    };
}

} // namespace cxbx::titles
