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
};

[[nodiscard]] constexpr Options ResolveOptions(std::uint32_t titleId, bool profilesEnabled, char gpuOverride)
{
    const auto profile = titles::Resolve(titleId, profilesEnabled);
    return { profile, gpuOverride ? gpuOverride == '1' : profile.nativeGpu };
}

const Options& Configure(std::uint32_t titleId);
const Options& Current();

// Maximum BMP files per scanout diagnostic in this guest process.
unsigned ScanoutDumpBudget();
} // namespace cxbx::runtime
