#pragma once

#include "core/title_profiles.h"

namespace cxbx::runtime
{
// Each guest process has one title. Kernel initialization can query defaults
// before the certificate has been read.
struct Options
{
    titles::Profile profile{};
    bool gpu = false;
    bool logicalSuspend = false;
};

[[nodiscard]] constexpr Options ResolveOptions(std::uint32_t titleId, bool profilesEnabled, char gpuOverride, char suspendOverride = 0)
{
    const auto profile = titles::Resolve(titleId, profilesEnabled);
    return { profile, gpuOverride ? gpuOverride == '1' : profile.nativeGpu,
             suspendOverride ? suspendOverride == '1' : profile.soulCalibur };
}

const Options& Configure(std::uint32_t titleId);
const Options& Current();

// Maximum BMP files per scanout diagnostic in this guest process.
unsigned ScanoutDumpBudget();
} // namespace cxbx::runtime
