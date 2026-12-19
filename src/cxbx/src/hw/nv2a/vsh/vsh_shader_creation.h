#pragma once

#include "core/vertex_shader_translator.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace XTL::VshShaderCreation
{
enum class Disposition
{
    CreateOnHost,
    ExecuteOnCpu,
    Reject,
};

struct Request
{
    VshDiagnostics::ShaderWordView xboxFunction;
    VshDiagnostics::ShaderWordView xboxDeclaration;
    bool isXboxFunction = false;
    bool hasDeclaration = false;
    VshDiagnostics::DiagnosticSink diagnosticSink = nullptr;
    // False when nothing but the CPU executor can run a vertex program: the
    // emulator-owned device has no shader execution, so a program the plan
    // would hand to the host device is executed on the CPU instead.
    bool hostExecutesVertexPrograms = true;
};

struct Plan
{
    Disposition disposition = Disposition::CreateOnHost;
    std::vector<std::uint32_t> translatedFunction;
    std::array<std::uint32_t, 128> translatedDeclaration{};
    std::size_t declarationTokenCount = 0;
    bool translatedDeclarationAvailable = false;
    // False when the declaration carries a tessellator or extension token
    // the CPU executor cannot fetch vertices through.
    bool declarationCpuCompatible = true;
    std::string reason;
};

[[nodiscard]] Plan BuildPlan(const Request& request);
} // namespace XTL::VshShaderCreation
