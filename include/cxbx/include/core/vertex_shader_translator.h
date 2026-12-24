// Portable API for NV2A vertex-shader translation, validation, and replay.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace XTL::VshDiagnostics
{
// Receives printf-style translator warnings. Recompilation adapters provide a
// non-null sink for their runtime environment.
using DiagnosticSink = void (*)(const char* format, ...);
using ShaderWordView = std::span<const std::uint32_t>;
using MutableShaderWordView = std::span<std::uint32_t>;

enum class XboxFunctionDisposition
{
    TranslateToHost,
    ExecuteOnCpu,
    Reject,
};

struct ValidationResult
{
    bool valid = false;
    std::size_t instructionIndex = 0;
    std::string message;
};

struct OptimizationResult
{
    bool valid = false;
    std::size_t beforeInstructionCount = 0;
    std::size_t afterInstructionCount = 0;
    std::size_t tokenCount = 0;
};

struct FunctionTranslationResult
{
    // Empty when the function cannot be translated to host bytecode.
    std::vector<std::uint32_t> tokens;
};

struct DeclarationTranslationResult
{
    XboxFunctionDisposition disposition = XboxFunctionDisposition::Reject;
    bool cpuCompatible = true;
    std::size_t tokenCount = 0;
    std::string reason;
    std::string cpuIncompatibilityReason;
};

struct VertexStreamView
{
    const void* data = nullptr;
    std::size_t byteSize = 0;
    std::size_t stride = 0;
};

struct RasterOutputs
{
    float fog[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float pointSize[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    std::uint8_t fogWriteMask = 0;
    std::uint8_t pointSizeWriteMask = 0;
};

struct TranslationCapture
{
    ShaderWordView xboxFunction;
    ShaderWordView d3dFunction;
    ShaderWordView xboxDeclaration;
    ShaderWordView d3dDeclaration;
    const char* rejectionReason = nullptr;
    const float* constants = nullptr;
    std::size_t constantFloatCount = 0;
    const float* inputs = nullptr;
    std::size_t inputFloatCount = 0;
    const char* inputSource = nullptr;
};

// Identify direct screen-space output without the XDK viewport epilogue.
bool WritesScreenPosition(ShaderWordView xboxFunction);

// Recover clip coordinates for a program that already emitted pixel positions.
// An infinite input RHW can produce zero W even with valid screen XY. Use
// affine interpolation in that case so clipping retains the pixel rectangle.
inline void ScreenToClipPosition(std::span<float, 4> position, float x, float y,
                                 float width, float height, float minZ, float maxZ)
{
    const float w = position[3] == 0.0f ? 1.0f : position[3];
    position[0] = ((position[0] - x) * 2.0f / width - 1.0f) * w;
    position[1] = (1.0f - (position[1] - y) * 2.0f / height) * w;
    const float range = maxZ - minZ;
    position[2] = range != 0.0f ? (position[2] - minZ) * w / range : 0.0f;
    position[3] = w;
}

// Execute loaded state instructions against the 192 shared constant registers.
bool ExecuteVertexStateShader(ShaderWordView instructions, std::span<float, 192 * 4> constants,
                              std::span<const float, 4> input);
std::uint32_t HashXboxFunction(ShaderWordView xboxFunction);
FunctionTranslationResult TranslateXboxFunction(ShaderWordView xboxFunction,
                                                DiagnosticSink diagnosticSink);
OptimizationResult OptimizeD3D8Function(MutableShaderWordView d3dFunction);
ValidationResult ValidateD3D8Function(ShaderWordView d3dFunction);
ValidationResult ValidateD3D8Translation(ShaderWordView xboxFunction,
                                         ShaderWordView d3dFunction);
XboxFunctionDisposition ClassifyXboxFunction(ShaderWordView xboxFunction,
                                             std::string& reason);
bool RequiresCpuFallback(ShaderWordView xboxFunction, std::string& reason);
DeclarationTranslationResult TranslateXboxDeclaration(ShaderWordView xboxDeclaration,
                                                      MutableShaderWordView d3dDeclaration);
bool ApplyXboxDeclarationConstants(ShaderWordView xboxDeclaration, const float* baseConstants,
                                   float* outputConstants, std::size_t constantFloatCount);
bool ExpandQuadListIndices(const std::uint32_t* sourceIndices, std::size_t sourceIndexCount,
                           std::vector<std::uint32_t>& expandedIndices);
float SelectRasterOutput(const float values[4], std::uint8_t writeMask, float fallback);
float ClampPointSize(float pointSize, float fallback, float maximum);
std::uint32_t PackD3DColor(const float color[4]);
std::uint32_t PackD3DSpecularFog(const float specular[4], const RasterOutputs& rasterOutputs);
// Bytes consumed per vertex in each stream, including declaration skips.
bool VertexStreamWidths(ShaderWordView declaration, std::span<std::size_t, 16> widths);
struct VertexDrawRange
{
    std::uint32_t first;
    std::uint32_t count;
    std::uint32_t indexBase;
};

// Compute the source range before expanding quads into triangle indices.
bool GetVertexDrawRange(std::uint32_t base, std::uint32_t count, const std::uint32_t* indices,
                        VertexDrawRange& range);
bool SelectVertexWindow(VertexStreamView& stream, std::size_t first, std::size_t count,
                        std::size_t width);
// Returns zero for malformed declarations or more than one vertex stream.
std::size_t InlineVertexStride(ShaderWordView xboxDeclaration);
inline constexpr std::size_t MaxDeclarationTokens = 128;

// Borrows the active streams for one draw. Prepare again after rebinding.
class VertexDecoder
{
  public:
    bool Prepare(ShaderWordView declaration, std::span<const VertexStreamView> streams);
    bool Decode(std::size_t vertexIndex, std::span<float, 16 * 4> inputs) const;

  private:
    struct Field
    {
        const std::uint8_t* source;
        std::size_t stride;
        std::uint8_t type;
        std::uint8_t reg;
    };
    std::array<Field, MaxDeclarationTokens> fields;
    std::size_t fieldCount = 0;
    std::size_t lastVertex = 0;
    bool ready = false;
};

bool DecodeXboxVertex(ShaderWordView xboxDeclaration, const VertexStreamView* streams,
                      std::size_t streamCount, std::size_t vertexIndex,
                      float* inputRegisters, std::size_t inputFloatCount);
struct VertexShaderOutput
{
    float position[4];
    float colors[8];
    float texCoords[16];
    RasterOutputs raster;
};

// Independent invocations share the program and constants of a draw.
// Each input points to a complete bank of 16 float4 registers.
// Raw PGRAPH programs have no XDK header and own the viewport transform.
bool RasterProgramWritesDiffuseRgb(ShaderWordView instructions, unsigned start);
bool ExecuteRasterVertexGroup(ShaderWordView instructions, unsigned start, const float* constants,
                              const float* const (&inputs)[4], VertexShaderOutput (&outputs)[4]);
bool ExecuteXboxVertexShaderGroup(ShaderWordView xboxFunction, const float* constants,
                                  const float* const (&inputs)[4], VertexShaderOutput (&outputs)[4]);
// Eight-vertex groups use AVX only when both CPU and OS support it.
// Otherwise they run as two ordinary groups.
bool WideVertexGroupsEnabled();
bool ExecuteRasterVertexGroup(ShaderWordView instructions, unsigned start, const float* constants,
                              const float* const (&inputs)[8], VertexShaderOutput (&outputs)[8]);
bool ExecuteXboxVertexShaderGroup(ShaderWordView xboxFunction, const float* constants,
                                  const float* const (&inputs)[8], VertexShaderOutput (&outputs)[8]);
bool ExecuteXboxVertexShader(ShaderWordView xboxFunction, const float* constants,
                             const float* inputRegisters, float* outputPosition,
                             float* outputColors, std::size_t outputColorFloatCount,
                             float* outputTexCoords, std::size_t outputTexCoordFloatCount,
                             RasterOutputs* outputRaster = nullptr);
std::vector<std::string> DecodeXboxFunction(ShaderWordView xboxFunction);
std::vector<std::string> DecodeD3D8Function(ShaderWordView d3dFunction);
std::vector<std::string> DecodeVertexDeclaration(ShaderWordView declaration);
void DumpRejectedTranslation(FILE* stream, const TranslationCapture& capture);
void DumpReplayCapture(FILE* stream, const TranslationCapture& capture);
} // namespace XTL::VshDiagnostics
