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
    bool snk = false;
    bool soulCalibur = false;
    bool whiteOut = false;
    bool singleCpu = false;
    bool lockableArgbTargets = false;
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
    const bool sharedRam = whiteOut || burnout3;
    const bool alias = sharedRam || soulCalibur;
    // Underground submits commands through native CDevice::KickOff.
    const bool gpu = alias || id == 0x45410047u;
    return {
        .sharedRam = sharedRam,
        .contiguousAlias = alias,
        .bakedViewport = alias,
        .nativeVblank = burnout3,
        .nativeGpu = gpu,
        .nativeD3D = gpu || id == 0x534E0006u,
        .snk = snk,
        .soulCalibur = soulCalibur,
        .whiteOut = whiteOut,
        .singleCpu = soulCalibur || truckers,
        .lockableArgbTargets = truckers,
    };
}

} // namespace cxbx::titles
