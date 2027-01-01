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
    bool sharedOverflow = false;
    bool batchArrayStrips = false;
    bool bakedViewport = false;
    bool nativeVblank = false;
    bool nativeGpu = false;
    bool nativeD3D = false;
    bool postProcessScanout = false;
    bool transientShadows = false;
    bool depthClamp = false;
    bool paddedScene = false;
    bool bloomAtlas = false;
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
    bool retainLevelUntilBind = false;
    bool guestAdpcmLocks = false;
    bool streamFlushIrql = false;
    std::uint8_t inlineIrqlReads = 0;
    bool nativeDsound = false;
    bool nativeXact = false;
    bool apuVoices = false;
    std::uint32_t contiguousStart = 0x01000000u;
    std::uint32_t contiguousEnd = 0x04000000u;
    std::uint32_t fixedHeapBytes = 0;
    // Burnout 2 streams prelinked resources into a descending arena below
    // 63 MiB. The course and traffic headers precede their payloads in RAM
    // even though the game requests the smaller header allocation first.
    std::uint32_t contiguousTop = 0;

    // Each car is read in one piece across its header and payload. The
    // header must land below the next allocation, clear of the track data.
    [[nodiscard]] constexpr std::uint32_t ContiguousSearchSize(std::uint32_t bytes) const
    {
        return contiguousTop && bytes == 0xE000u ? 0xE000u + 0xF8000u : bytes;
    }

    [[nodiscard]] constexpr std::uint32_t PreferredContiguousBase(std::uint32_t bytes) const
    {
        if(!contiguousTop)
            return 0;
        switch(bytes)
        {
            case 0x64000: return 0x0381C000u;
            case 0x5D000: return 0x02877000u;
            default: return 0;
        }
    }

    constexpr bool operator==(const Profile&) const = default;
};

struct NativeTitle
{
    std::uint8_t reads;
    bool streamFlush;
};

// Each count includes only the recognized inline IRQL reads in the
// executable sections. A different build must pass the runtime count check.
constexpr NativeTitle NativeLibraries(std::uint32_t id) noexcept
{
    switch(id)
    {
        case 0x41430006u: return { 8, true }; // Burnout
        case 0x41560018u: return { 25, true }; // Pitfall - The Lost Expedition
        case 0x4156003Cu: return { 6, true }; // Tony Hawk's Underground 2
        case 0x4156005Du: return { 8, true }; // Call of Duty 3
        case 0x4253000Au: return { 8, true }; // Malice
        case 0x43430007u: return { 8, true }; // Marvel vs. Capcom 2 - New Age of Heroes
        case 0x4343000Fu: return { 25, true }; // Street Fighter Anniversary Collection
        case 0x43430016u: return { 12, true }; // Darkwatch
        case 0x45410015u: return { 6, false }; // Pirates - The Legend of Black Kat
        case 0x45410083u: return { 8, true }; // Black
        case 0x4541009Eu: return { 7, false }; // Need for Speed - Carbon
        case 0x454100A6u: return { 8, true }; // FIFA 07
        case 0x4541038Au: return { 8, true }; // Marvel Nemesis - Rise of the Imperfects
        case 0x454D0017u: return { 8, true }; // Big Mutha Truckers 2
        case 0x45530006u: return { 5, true }; // Blood Omen 2 - The Legacy of Kain Series
        case 0x4553000Fu: return { 6, true }; // Legacy of Kain - Defiance
        case 0x46530002u: return { 7, false }; // Otogi - Myth of Demons
        case 0x49460001u: return { 8, true }; // Ex-Chaser
        case 0x4947001Cu: return { 8, true }; // Micro Machines
        case 0x49580001u: return { 12, true }; // Bard's Tale, The
        case 0x4A410005u: return { 7, false }; // Goblin Commander - Unleash the Horde
        case 0x4B4E001Bu: return { 7, false }; // Teenage Mutant Ninja Turtles
        case 0x4B4E001Fu: return { 8, true }; // Silent Hill 4 - The Room
        case 0x4C41000Du: return { 8, true }; // Armed and Dangerous
        case 0x4C41001Fu: return { 8, true }; // LEGO Star Wars II - The Original Trilogy
        case 0x4D4A0001u: return { 8, true }; // BloodRayne
        case 0x4D530008u: return { 6, false }; // Night Caster - Defeat the Darkness
        case 0x4D53000Cu: return { 8, true }; // Kakuto Chojin
        case 0x4D530027u: return { 25, true }; // Whacked!
        case 0x4D530032u: return { 25, true }; // Shenmue II
        case 0x4D530065u: return { 7, false }; // Blinx 2
        case 0x4D570016u: return { 25, true }; // Psi-Ops - The Mindgate Conspiracy
        case 0x4D570029u: return { 25, true }; // Mortal Kombat - Shaolin Monks
        case 0x4E4D000Cu: return { 7, false }; // Spawn - Armageddon
        case 0x52410008u: return { 8, true }; // Gunmetal
        case 0x53450008u: return { 7, false }; // The House of the Dead III
        case 0x5345002Au: return { 25, true }; // Worms 3D
        case 0x534E0001u: return { 12, true }; // SNK vs. Capcom - SVC Chaos
        case 0x54410001u: return { 7, true }; // Kikou Heidan J-Phoenix +
        case 0x5443000Au: return { 8, true }; // Fatal Frame II - Crimson Butterfly - Director's Cut
        case 0x5443000Du: return { 7, false }; // Ninja Gaiden Black
        case 0x544D000Du: return { 24, false }; // Disney's The Haunted Mansion
        case 0x544D0013u: return { 8, true }; // Knights of the Temple II
        case 0x54510008u: return { 8, true }; // MotoGP
        case 0x54510027u: return { 8, true }; // Nickelodeon SpongeBob SquarePants - The Movie
        case 0x54510088u: return { 8, true }; // MotoGP - Ultimate Racing Technology 3
        case 0x54510089u: return { 25, true }; // Hot Wheels - Stunt Track Challenge
        case 0x5451008Bu: return { 22, true }; // Nickelodeon Tak 2 - The Staff of Dreams
        case 0x545100F4u: return { 22, true }; // Nickelodeon Tak - The Great Juju Challenge
        case 0x54530002u: return { 8, true }; // Barbarian
        case 0x55530009u: return { 25, true }; // XIII
        case 0x55530058u: return { 8, true }; // Prince of Persia - The Two Thrones
        case 0x56550007u: return { 8, true }; // Hunter - The Reckoning
        case 0x5655000Eu: return { 7, false }; // Enclave
        case 0x56550034u: return { 8, true }; // Spyro - A Hero's Tail
        case 0x58490004u: return { 8, true }; // Black Stone - Magic & Steel
        case 0x5A440004u: return { 12, true }; // Alien Hominid
        default: return {};
    }
}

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
    const bool burnout2 = id == 0x41430019u;
    const bool burnout3 = id == 0x4541005Bu;
    // Shadow the Hedgehog reads disc data directly into the physical RAM
    // view. Host file I/O needs mapped pages even when D3D runs through HLE.
    const bool shadow = id == 0x53450086u;
    // Burnout Revenge submits native D3D8LTCG commands and reads back
    // physical memory through the CPU's identity mapping.
    const bool revenge = id == 0x45410076u;
    // Animaniacs, GTA III and Psychonauts copy from the physical view.
    // Tony Hawk's Pro Skater 2x uses aligned loads from the AGP view.
    // Manhunt uses non-temporal MMX stores in the physical view.
    const bool directRamAccess = id == 0x494F0003u || revenge || id == 0x5454000Eu ||
                                 id == 0x4D4A0012u || id == 0x41560001u || id == 0x54540019u;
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
    const bool warriorWithin = id == 0x5553003Bu;
    const bool ssx = id == 0x4541003Cu;
    const bool thing = id == 0x5655000Du;
    const bool taoFeng = id == 0x4D530014u;
    const bool forza = id == 0x4D53006Eu;
    // Blinx swizzles and reads back textures through the physical RAM view.
    const bool blinx = id == 0x4D530013u;
    const bool otogi = id == 0x46530002u;
    const auto native = NativeLibraries(id);
    const bool nativeGames = native.reads || blinx || forza || taoFeng || darkAlliance || darkAlliance2 ||
                             demonStone || dino || ghoulies || moto || sandsOfTime || warriorWithin || ssx || thing;
    const bool conker = id == 0x4D530051u;
    const bool crashNitroKart = id == 0x5655001Fu;
    const bool heroes = id == 0x49470013u;
    const bool ultimate = id == 0x54430006u;
    const bool fatalFrame = id == 0x54430004u;
    const bool fatalFrame2 = id == 0x5443000Au;
    const bool mostWanted = id == 0x4541007Bu;
    const bool underground2 = id == 0x4541005Au;
    const bool panzer = id == 0x53450007u;
    const bool vanHelsing = id == 0x56550029u;
    const bool genmaOnimusha = id == 0x43430001u;
    const bool silentHill2 = id == 0x4B4E0004u;
    const bool sonicRiders = id == 0x53450087u;
    // Keep resources and voice objects with the guest libraries that
    // created them. These titles submit directly to both GPU and APU.
    const bool nativeRetail = nativeGames || burnout2 || truckers || conker || ultimate || crashNitroKart || heroes || fatalFrame ||
                              mostWanted || underground2 || panzer || silentHill2 || sonicRiders;
    const bool fiveIrqlReads = soulCalibur || thing || demonStone;
    const bool sevenIrqlReads = blinx || darkAlliance || moto || shadow || mostWanted || sonicRiders || crashNitroKart ||
                                underground2 || heroes || panzer || sandsOfTime || ultimate;
    const bool eightIrqlReads = taoFeng || darkAlliance2 || warriorWithin;
    const std::uint8_t irqlReads = fiveIrqlReads ? 5 : (conker || ghoulies)       ? 10
                                                   : (forza || burnout2)          ? 12
                                                   : eightIrqlReads               ? 8
                                                   : sevenIrqlReads               ? 7
                                                   : (silentHill2 || dino || ssx) ? 21
                                                                                  : 0;
    const bool alias = whiteOut || burnout3 || soulCalibur || nativeRetail;
    // Genma uses native D3D8 3948. Underground submits through native CDevice::KickOff.
    const bool gpu = alias || genmaOnimusha || id == 0x45410047u || dashboard || beyond ||
                     id == 0x534E0008u || id == 0x4D4A0012u;
    return {
        // Soul Calibur II's movie decoder writes directly to the physical
        // view of low RAM using MMX stores. It also needs the extra arena.
        // Burnout 2 streams disc data into physical memory. Genma writes
        // vertex data into the same view with x87 stores.
        .sharedRam = alias || shadow || directRamAccess || dashboard || beyond || genmaOnimusha,
        // Genma's vertex buffers spill past the low RAM window. Keep
        // their low 28 bits distinct from the existing GPU allocations.
        .contiguousAlias = alias || genmaOnimusha,
        .sharedOverflow = blinx || id == 0x4D530065u,
        .batchArrayStrips = blinx,
        // The dashboard overlays and Beyond Good & Evil's scene matrices
        // already include pixel scaling. Kelvin retains the viewport scale
        // from the preceding vertex program.
        .bakedViewport = alias || dashboard || beyond,
        .nativeVblank = burnout3 || dashboard || nativeRetail,
        .nativeGpu = gpu,
        .nativeD3D = gpu || revenge || id == 0x534E0006u,
        .postProcessScanout = beyond || forza,
        .transientShadows = darkAlliance,
        .depthClamp = forza,
        .paddedScene = forza,
        .bloomAtlas = warriorWithin || id == 0x55530058u,
        .snk = snk,
        .soulCalibur = soulCalibur,
        .whiteOut = whiteOut,
        .pentiumThreeQuery = moto,
        // These XAPI builds destroy heaps through the guest RTL. The
        // guest walks the heap's segment and virtual allocation lists.
        .nativeHeap = nativeGames || whiteOut || panzer || ultimate || crashNitroKart,
        .mirrorDspState = nativeGames || conker || ultimate,
        // These games rely on an insertion event to finish connecting the pad.
        .deferGamepadEnumeration = otogi || id == 0x4B4E001Bu || id == 0x4D53000Cu || id == 0x4D570029u ||
                                   darkAlliance || darkAlliance2 || moto || heroes || genmaOnimusha ||
                                   id == 0x4A410005u || id == 0x54510008u || id == 0x45530006u,
        .nativeDsoundTeardown = underground2,
        .deferMovieDecommit = darkAlliance2,
        .preserveRaceSurface = underground2,
        .skipBloomComposite = conker,
        .suballocatedRing = conker,
        .directMapContiguous = conker || forza || taoFeng,
        // Forza indexes a page bitmap with a signed address shift.
        .lowVirtualHeap = conker || forza,
        .earlyFlipQueue = silentHill2 || genmaOnimusha,
        .nativeSwapNotification = ghoulies,
        .waitForDiscApc = silentHill2,
        .completeDiscReadAhead = taoFeng || forza,
        .forzaCache = forza,
        .singleCpu = (native.reads && !otogi) || blinx || forza || taoFeng || ssx || thing || moto ||
                     soulCalibur || truckers || shadow || crashNitroKart || conker || ultimate || id == 0x534E0006u,
        .lockableArgbTargets = truckers,
        .retainLevelUntilBind = vanHelsing,
        .guestAdpcmLocks = vanHelsing,
        .streamFlushIrql = native.streamFlush || eightIrqlReads || forza || burnout2,
        .inlineIrqlReads = native.reads ? native.reads : irqlReads,
        // Soul Calibur II downloads a DSP image and drives guest APU voices.
        // Keep its audio objects with the guest library until that DSP path is
        // available through the HLE DirectSoundCreate implementation.
        .nativeDsound = nativeRetail || soulCalibur,
        .nativeXact = forza || burnout2 || id == 0x534E0001u || id == 0x5A440004u,
        .apuVoices = soulCalibur || id == 0x5345000Au || nativeRetail,
        // Fatal Frame reserves 0x01000000..0x0253A000 for its own data.
        // SSX 3 needs room below 64 MiB for its 44.5 MiB course heap and GPU buffers.
        .contiguousStart = fatalFrame ? 0x02540000u : (ssx || forza || fatalFrame2) ? 0x00880000u
                                                                     : 0x01000000u,
        // Fatal Frame II reserves a virtual heap at 0x03800000 that
        // crosses the 64 MiB boundary. Leave the entire range available.
        .contiguousEnd = fatalFrame2 ? 0x03800000u : 0x04000000u,
        .fixedHeapBytes = fatalFrame2 ? 0x00CB3000u : 0u,
        .contiguousTop = burnout2 ? 0x03F00000u : 0u,
    };
}

} // namespace cxbx::titles
