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
    bool snk = false;
    bool soulCalibur = false;
    bool whiteOut = false;
    bool singleCpu = false;
    bool lockableArgbTargets = false;
    std::uint8_t inlineIrqlReads = 0;
    bool nativeDsound = false;
    bool apuVoices = false;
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
    const bool alias = whiteOut || burnout3 || soulCalibur;
    // Underground submits commands through native CDevice::KickOff.
    const bool gpu = alias || id == 0x45410047u || dashboard || beyond;
    return {
        // Soul Calibur II's movie decoder writes directly to the physical
        // view of low RAM using MMX stores. It also needs the extra arena.
        .sharedRam = whiteOut || burnout3 || shadow || dashboard || beyond || soulCalibur,
        .contiguousAlias = alias,
        // The dashboard overlays and Beyond Good & Evil's scene matrices
        // already include pixel scaling. Kelvin retains the viewport scale
        // from the preceding vertex program.
        .bakedViewport = alias || dashboard || beyond,
        .nativeVblank = burnout3 || dashboard,
        .nativeGpu = gpu,
        .nativeD3D = gpu || id == 0x534E0006u,
        .postProcessScanout = beyond,
        .snk = snk,
        .soulCalibur = soulCalibur,
        .whiteOut = whiteOut,
        .singleCpu = soulCalibur || truckers || shadow,
        .lockableArgbTargets = truckers,
        .inlineIrqlReads = static_cast<std::uint8_t>(soulCalibur ? 5 : shadow ? 7 : 0),
        .nativeDsound = id == 0x4541005Au,
        .apuVoices = soulCalibur || id == 0x5345000Au, // Jet Set Radio Future
    };
}

} // namespace cxbx::titles
