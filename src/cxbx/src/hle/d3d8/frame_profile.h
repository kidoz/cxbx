// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_D3D8_FRAME_PROFILE_H
#define CXBX_D3D8_FRAME_PROFILE_H

#include "core/profile_clock.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace cxbx::d3d8
{
// Frame profile (CXBX_FRAME_PROFILE=1): coarse per-frame host-cost split for
// the push-buffer path, printed every 128 Swaps.
struct EmuDrawCosts
{
    cxbx::ProfileTime draws, deferred, clip, range, stage, expand;
    unsigned byteBinds, paletteBinds;
    std::uint64_t texels;
    double submitNs;
    unsigned checks;
};

enum class EmuReadKind : unsigned
{
    Range,
    Texture,
    Descriptor,
    Vertices,
    Palette,
    Count
};

struct EmuReadCost
{
    cxbx::ProfileTime ticks;
    std::uint64_t bytes;
    unsigned calls;
};

struct EmuShaderCosts
{
    unsigned long hash;
    unsigned draws;
    unsigned changes;
    std::uint64_t vertices;
    std::uint64_t tail;
    double transformNs;
    double executeNs;
};

struct EmuFrameProfile
{
    bool enabled;
    bool checked;
    EmuDrawCosts costs;
    std::array<EmuReadCost, static_cast<unsigned>(EmuReadKind::Count)> reads;
    double frameNs;
    double replayNs;
    double cpuDrawNs;
    double transformNs;
    double swapTransformNs;
    double longestTransformNs;
    unsigned long longestShader;
    std::uint64_t shaderVertices;
    std::array<EmuShaderCosts, 64> shaders;
    unsigned long lastShader;
    unsigned otherShaders;
    double applyNs;
    unsigned long frames;
    cxbx::ProfileTime lastSwap;
};
inline thread_local EmuFrameProfile g_FrameProfile = {};

// Use only inside host-side helpers. A guest ABI wrapper may restore guest
// FS before its local destructors run, which would invalidate a host clock call.
struct EmuDrawTimer
{
    cxbx::ProfileTime& ticks;
    cxbx::ProfileTime start{};

    EmuReadCost* read = nullptr;

    EmuDrawTimer(EmuReadKind kind, std::size_t bytes) : EmuDrawTimer(g_FrameProfile.costs.range)
    {
        if(start)
        {
            ++g_FrameProfile.costs.checks;
            read = &g_FrameProfile.reads[static_cast<unsigned>(kind)];
            read->bytes += bytes;
            ++read->calls;
        }
    }

    explicit EmuDrawTimer(cxbx::ProfileTime& total) : ticks(total)
    {
        if(g_FrameProfile.enabled)
        {
            start = cxbx::ProfileNow();
        }
    }

    ~EmuDrawTimer()
    {
        if(start)
        {
            const auto elapsed = cxbx::ProfileNow() - start;
            ticks += elapsed;
            if(read)
            {
                read->ticks += elapsed;
            }
        }
    }
};

void EmuFrameProfileStart(cxbx::ProfileTime& start);
void EmuFrameProfileAccumulate(double& total, cxbx::ProfileTime start);
void EmuFrameProfileFrame();
} // namespace cxbx::d3d8

#endif
