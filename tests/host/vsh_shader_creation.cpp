// Host coverage for the vertex-shader creation plan when only the CPU can
// execute programs: a program the plan would hand to the host device must
// reach the CPU executor whenever its declaration lets the executor fetch
// vertices, and every other outcome must stay what it was.
#include "vsh_shader_creation.h"

#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <iterator>

namespace
{

int g_failures = 0;

void Check(bool condition, const char* name)
{
    if(!condition)
    {
        std::fprintf(stderr, "FAIL %s\n", name);
        ++g_failures;
    }
}

void Report(const char* format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    std::fputc('\n', stderr);
    va_end(arguments);
}

// Four DP4 rows at NV2A slots 96..99 map to distinct VS 1.1 constants c0..c3.
constexpr std::uint32_t kTranslatableProgram[] = {
    0x00052078u,
    0x00000000u,
    0x00EC001Bu,
    0x0836186Cu,
    0x00008800u,
    0x00000000u,
    0x00EC201Bu,
    0x0836186Cu,
    0x00004800u,
    0x00000000u,
    0x00EC401Bu,
    0x0836186Cu,
    0x00002800u,
    0x00000000u,
    0x00EC601Bu,
    0x0836186Cu,
    0x00001800u,
    0x00000000u,
    0x0020061Bu,
    0x0836006Cu,
    0x0000F819u,
};

// A program the classifier keeps on the CPU (live RCC).
constexpr std::uint32_t kCpuProgram[] = {
    0x00012078u,
    0x00000000u,
    0x06000000u,
    0x00000000u,
    0x2000F805u,
};

// Stream 0, register 0 of a type both paths read, END.
constexpr std::uint32_t kDeclaration[] = {
    0x10000000u,
    0x40020000u,
    0xFFFFFFFFu,
};

// The same behind a tessellator token, which the CPU executor cannot fetch
// vertices through.
constexpr std::uint32_t kTessellatorDeclaration[] = {
    0x60000000u,
    0x10000000u,
    0x40020000u,
    0xFFFFFFFFu,
};

constexpr bool kHostExecutes = true;
constexpr bool kCpuOnly = false;
} // namespace

int main()
{
    using XTL::VshShaderCreation::Disposition;
    using XTL::VshShaderCreation::Plan;

    // The device that executes translated programs: unchanged.
    const Plan hostPlan = XTL::VshShaderCreation::BuildPlan({
        kTranslatableProgram,
        kDeclaration,
        true,
        true,
        Report,
        kHostExecutes,
    });
    Check(hostPlan.disposition == Disposition::CreateOnHost &&
              !hostPlan.translatedFunction.empty() &&
              hostPlan.declarationCpuCompatible,
          "host device keeps the translated program");

    // Only the CPU executes programs: the translated program moves to it.
    const Plan cpuPlan = XTL::VshShaderCreation::BuildPlan({
        kTranslatableProgram,
        kDeclaration,
        true,
        true,
        Report,
        kCpuOnly,
    });
    Check(cpuPlan.disposition == Disposition::ExecuteOnCpu &&
              cpuPlan.reason == "no_host_vertex_execution" &&
              cpuPlan.translatedFunction.empty() &&
              !cpuPlan.translatedDeclarationAvailable &&
              cpuPlan.declarationTokenCount == std::size(kDeclaration),
          "CPU-only device executes the translated program on the CPU");

    // A declaration the executor cannot fetch through keeps its outcome.
    const Plan tessellatorPlan = XTL::VshShaderCreation::BuildPlan({
        kTranslatableProgram,
        kTessellatorDeclaration,
        true,
        true,
        Report,
        kCpuOnly,
    });
    Check(tessellatorPlan.disposition == Disposition::CreateOnHost &&
              !tessellatorPlan.declarationCpuCompatible &&
              !tessellatorPlan.translatedFunction.empty(),
          "CPU-only device leaves an unfetchable declaration on the host");

    // No declaration: the executor has nothing to fetch through.
    const Plan barePlan = XTL::VshShaderCreation::BuildPlan({
        kTranslatableProgram,
        {},
        true,
        false,
        Report,
        kCpuOnly,
    });
    Check(barePlan.disposition == Disposition::CreateOnHost &&
              barePlan.declarationCpuCompatible,
          "CPU-only device leaves a declaration-less program on the host");

    // A program already classified for the CPU is untouched.
    const Plan classifiedPlan = XTL::VshShaderCreation::BuildPlan({
        kCpuProgram,
        kDeclaration,
        true,
        true,
        Report,
        kCpuOnly,
    });
    Check(classifiedPlan.disposition == Disposition::ExecuteOnCpu &&
              classifiedPlan.reason == "rcc_requires_clamp",
          "CPU-only device keeps the classified CPU program as it was");

    // Rejections are not softened.
    const Plan rejectedPlan = XTL::VshShaderCreation::BuildPlan({
        kCpuProgram,
        {},
        true,
        false,
        Report,
        kCpuOnly,
    });
    Check(rejectedPlan.disposition == Disposition::Reject &&
              rejectedPlan.reason == "cpu_fallback_requires_declaration",
          "CPU-only device still rejects a CPU program without a declaration");

    if(g_failures == 0)
    {
        std::puts("vertex-shader creation plan: CPU-only routing verified");
    }
    return g_failures == 0 ? 0 : 1;
}
