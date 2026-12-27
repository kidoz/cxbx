// SPDX-License-Identifier: GPL-2.0-or-later
#include "frame_profile.h"
#include "core/environment.h"
#include "fs_emulation.h"
#include <cstdio>

namespace cxbx::d3d8
{
static bool ProfileEnabled(const char* name)
{
    char value[2]{};
    return platform::ReadEnvironment(name, value, sizeof(value)) == 1;
}

static void EmuFrameProfileInitialize()
{
    if(!g_FrameProfile.checked)
    {
        g_FrameProfile.checked = true;
        g_FrameProfile.enabled = ProfileEnabled("CXBX_FRAME_PROFILE");
        if(g_FrameProfile.enabled)
        {
            g_FrameProfile.lastSwap = cxbx::ProfileNow();
        }
    }
}

void EmuFrameProfileStart(cxbx::ProfileTime& start)
{
    EmuFrameProfileInitialize();
    start = g_FrameProfile.enabled ? cxbx::ProfileNow() : 0;
}

void EmuFrameProfileAccumulate(double& total, cxbx::ProfileTime start)
{
    if(g_FrameProfile.enabled)
    {
        total += static_cast<double>(cxbx::ProfileNow() - start);
    }
}

void EmuFrameProfileFrame(void)
{
    EmuFrameProfileInitialize();
    if(!g_FrameProfile.enabled)
    {
        return;
    }
    const auto now = cxbx::ProfileNow();
    g_FrameProfile.frameNs += static_cast<double>(now - g_FrameProfile.lastSwap);
    g_FrameProfile.lastSwap = now;

    static const bool detail = ProfileEnabled("CXBX_VK_PROFILE");
    if(detail)
    {
        const auto us = [](cxbx::ProfileTime ns)
        {
            return ns / 1000;
        };
        const auto timing = EmuTakeGuestTiming();
        const auto& costs = g_FrameProfile.costs;
        printf("D3DCOST| v=1 guest=%lld returns=%u cpu_draw=%lld deferred=%lld clip=%lld "
               "range=%lld checks=%u stage=%lld submit=%lld\n",
               timing.enabled ? us(timing.elapsed) : -1LL, timing.returns,
               us(costs.draws), us(costs.deferred), us(costs.clip), us(costs.range),
               costs.checks, us(costs.stage), static_cast<long long>(costs.submitNs / 1000.0));
        printf("D3DTEX| v=1 byte_binds=%u palette_binds=%u texels=%llu expand=%lld\n",
               costs.byteBinds, costs.paletteBinds, costs.texels, us(costs.expand));
        g_FrameProfile.costs = {};
        printf("D3DSTAT| v=1 transform_us=%llu max_us=%llu shader=%08lX\n",
               static_cast<unsigned long long>(g_FrameProfile.swapTransformNs / 1000.0),
               static_cast<unsigned long long>(g_FrameProfile.longestTransformNs / 1000.0),
               g_FrameProfile.longestShader);
        g_FrameProfile.swapTransformNs = 0;
        g_FrameProfile.longestTransformNs = 0;
        g_FrameProfile.longestShader = 0;
    }
    if(++g_FrameProfile.frames < 128)
    {
        return;
    }

    const double frameMs = g_FrameProfile.frameNs / 128.0 / 1000000.0;
    const double replayMs = g_FrameProfile.replayNs / 128.0 / 1000000.0;
    const double cpuDrawMs = g_FrameProfile.cpuDrawNs / 128.0 / 1000000.0;
    const double applyMs = g_FrameProfile.applyNs / 128.0 / 1000000.0;
    printf("FRMPROF| frame=%.2fms replay=%.2fms (cpuDraw=%.2fms apply=%.2fms) other=%.2fms "
           "transform=%.3fms vertices=%llu\n",
           frameMs, replayMs, cpuDrawMs, applyMs, frameMs - replayMs,
           g_FrameProfile.transformNs / 128000000.0, g_FrameProfile.shaderVertices);
    fflush(stdout);
    static constexpr const char* readNames[] = { "range", "texture", "descriptor", "vertices", "palette" };
    static_assert(std::size(readNames) == static_cast<unsigned>(EmuReadKind::Count));
    for(std::size_t i = 0; i < g_FrameProfile.reads.size(); ++i)
    {
        auto& read = g_FrameProfile.reads[i];
        if(!read.calls)
        {
            continue;
        }
        printf("D3DREAD| v=1 kind=%s calls=%u bytes=%llu us=%lld\n",
               readNames[i], read.calls, read.bytes, read.ticks / 1000);
        read = {};
    }
    for(auto& cost : g_FrameProfile.shaders)
    {
        if(!cost.draws)
        {
            break;
        }
        printf("VSHCOST| v=1 hash=%08lX draws=%u changes=%u vertices=%llu tail=%llu "
               "transform_us=%llu execute_us=%llu\n",
               cost.hash, cost.draws, cost.changes, cost.vertices, cost.tail,
               static_cast<unsigned long long>(cost.transformNs / 1000.0),
               static_cast<unsigned long long>(cost.executeNs / 1000.0));
        cost = {};
    }
    if(g_FrameProfile.otherShaders)
    {
        printf("VSHCOST| overflow draws=%u\n", g_FrameProfile.otherShaders);
    }
    g_FrameProfile.otherShaders = 0;
    g_FrameProfile.frameNs = 0;
    g_FrameProfile.replayNs = 0;
    g_FrameProfile.cpuDrawNs = 0;
    g_FrameProfile.transformNs = 0;
    g_FrameProfile.shaderVertices = 0;
    g_FrameProfile.applyNs = 0;
    g_FrameProfile.frames = 0;
}

} // namespace cxbx::d3d8
