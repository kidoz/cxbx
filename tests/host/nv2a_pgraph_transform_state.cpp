#include "hw/nv2a_pgraph_transform_state.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstdint>

namespace
{

bool ExpectEqual(std::uint32_t actual, std::uint32_t expected,
                 const char* message) noexcept
{
    if(actual == expected)
    {
        return true;
    }

    std::fprintf(stderr, "%s: expected 0x%08X, got 0x%08X\n", message,
                 expected, actual);
    return false;
}

bool ExpectFloatBits(float actual, std::uint32_t expected,
                     const char* message) noexcept
{
    return ExpectEqual(std::bit_cast<std::uint32_t>(actual), expected, message);
}

bool Expect(bool condition, const char* message) noexcept
{
    if(condition)
    {
        return true;
    }

    std::fprintf(stderr, "%s\n", message);
    return false;
}

bool CheckViewportScaleAppliedOnce() noexcept
{
    // Both encodings place the vertex at NDC (+1/2, -1/2) in a 640x480
    // viewport. Keep the same nontrivial registers for both draws.
    cxbx::nv2a::PgraphTransformState state{};
    state.viewportOffset = { 320.0f, 240.0f, 0.0f, 0.0f };
    state.viewportScale = { 320.0f, -240.0f, 1.0f, 1.0f };
    constexpr std::array position{ 1.0f, -1.0f, 1.0f, 2.0f };
    constexpr std::array expected{ 480.0f, 360.0f, 0.5f };
    const auto clip = cxbx::nv2a::TransformPgraphFixedFunctionPosition(
        state, { position });

    state.compositeMatrix[0] = 320.0f;
    state.compositeMatrix[5] = -240.0f;
    const auto baked = cxbx::nv2a::TransformPgraphFixedFunctionPosition(
        state, { position, true });

    return Expect(clip.screenPosition == expected,
                  "clip-space draw lost viewport scale or Y inversion") &&
           Expect(baked.screenPosition == expected,
                  "pre-scaled draw applied the viewport twice");
}

} // namespace

int main() noexcept
{
    using cxbx::nv2a::PgraphTransformMethod;
    using cxbx::nv2a::PgraphTransformState;

    PgraphTransformState camera{};
    // Translate (1, 0, 0) to (3, 4, 0). Radial fog sees five units
    // even though the projected W is one and eye-space Z is zero.
    constexpr float modelView[] = { 1, 0, 0, 2, 0, 1, 0, 4, 0, 0, 1, 0, 0, 0, 0, 1 };
    for(unsigned i = 0; i < 16; ++i)
        if(!ApplyPgraphTransformMethod(camera, 0x0480u + i * 4, std::bit_cast<std::uint32_t>(modelView[i])))
            return 1;
    if(!ApplyPgraphTransformMethod(camera, 0x04C0u, 0x40800000u) ||
       !ExpectFloatBits(camera.constants[16 * 4], 0x40800000u, "second model-view bank") ||
       !ExpectFloatBits(PgraphRadialFogDistance(camera, { 1, 0, 0, 1 }), 0x40A00000u, "eye distance") ||
       !ExpectFloatBits(PgraphRadialFogDistance(camera, { 0, 0, 0, 0 }), 0, "direction ignores translation") ||
       !CheckViewportScaleAppliedOnce())
    {
        return 1;
    }

    PgraphTransformState state{};
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphTransformVectorComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(state.viewportOffset[component], 0,
                            "default viewport offset") ||
           !ExpectFloatBits(state.viewportScale[component], 0x3F800000u,
                            "default viewport scale"))
        {
            return 1;
        }
    }
    for(std::uint32_t element = 0;
        element < cxbx::nv2a::PgraphTransformMatrixElementCount; ++element)
    {
        const std::uint32_t expected =
            element % 5u == 0 ? 0x3F800000u : 0u;
        if(!ExpectFloatBits(state.compositeMatrix[element], expected,
                            "default composite matrix"))
        {
            return 1;
        }
    }
    for(const std::uint32_t word : state.program)
    {
        if(!ExpectEqual(word, 0, "default program word"))
        {
            return 1;
        }
    }
    for(const float component : state.constants)
    {
        if(!ExpectFloatBits(component, 0, "default transform constant"))
        {
            return 1;
        }
    }
    if(!ExpectEqual(state.programWriteWord, 0,
                    "default program upload cursor") ||
       !ExpectEqual(state.programInstructionCount, 0,
                    "default program instruction count") ||
       !ExpectEqual(state.programStart, 0, "default program start") ||
       !ExpectEqual(state.executionMode, 0, "default execution mode") ||
       !ExpectEqual(state.constantWriteComponent, 0,
                    "default constant upload cursor"))
    {
        return 1;
    }

    // A pre-scaled composite matrix still needs the perspective divide
    // and subpixel viewport offset when the XDK clears the scale vector.
    PgraphTransformState prescaled{};
    prescaled.compositeMatrix[5] = 1.75f;
    prescaled.viewportOffset = { 0.03125f, 28.5f, 0.0f, 0.0f };
    for(const auto& scale : { std::array{ 0.0f, -0.0f, 0.0f, 0.0f },
                              std::array{ 320.0f, -398.5f, 1.0f, 0.0f } })
    {
        prescaled.viewportScale = scale;
        const auto projected = cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            prescaled, { { 480.0f, 160.0f, 1.0f, 2.0f }, true });
        if(projected.screenPosition != std::array{ 240.03125f, 168.5f, 0.5f })
        {
            std::fprintf(stderr, "pre-scaled composite position changed\n");
            return 1;
        }
    }

    const auto clip = cxbx::nv2a::TransformPgraphFixedFunctionPosition(
        prescaled, { { 1.0f, 0.0f, 1.0f, 2.0f } });
    if(clip.screenPosition != std::array{ 160.03125f, 28.5f, 0.5f })
    {
        std::fprintf(stderr, "clip-space viewport scale was ignored\n");
        return 1;
    }

    PgraphTransformState transformState{};
    transformState.compositeMatrix = {
        1.0f,
        2.0f,
        3.0f,
        4.0f,
        5.0f,
        6.0f,
        7.0f,
        8.0f,
        9.0f,
        10.0f,
        11.0f,
        12.0f,
        13.0f,
        14.0f,
        15.0f,
        16.0f,
    };
    transformState.viewportOffset = {
        10.0f, 20.0f, 30.0f, 40.0f
    };
    const cxbx::nv2a::PgraphFixedFunctionTransformInput
        transformInput{ { 1.0f, 2.0f, 3.0f, 4.0f } };
    const auto transformResult =
        cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            transformState, transformInput);
    const std::array<float,
                     cxbx::nv2a::PgraphTransformVectorComponentCount>
        expectedHomogeneous{ 30.0f, 70.0f, 110.0f, 150.0f };
    const float expectedInverseW = 1.0f / 150.0f;
    const std::array<float,
                     cxbx::nv2a::PgraphFixedFunctionScreenComponentCount>
        expectedScreen{
            30.0f * expectedInverseW + 10.0f,
            70.0f * expectedInverseW + 20.0f,
            110.0f * expectedInverseW,
        };
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphTransformVectorComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(
               transformResult.homogeneousPosition[component],
               std::bit_cast<std::uint32_t>(
                   expectedHomogeneous[component]),
               "fixed-function homogeneous position"))
        {
            return 1;
        }
    }
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphFixedFunctionScreenComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(
               transformResult.screenPosition[component],
               std::bit_cast<std::uint32_t>(expectedScreen[component]),
               "fixed-function screen position"))
        {
            return 1;
        }
    }
    if(!ExpectFloatBits(
           transformResult.inverseW,
           std::bit_cast<std::uint32_t>(expectedInverseW),
           "fixed-function inverse w"))
    {
        return 1;
    }

    PgraphTransformState nearZeroState{};
    nearZeroState.viewportOffset = {
        10.0f, -20.0f, 30.0f, 40.0f
    };
    const cxbx::nv2a::PgraphFixedFunctionTransformInput
        nearZeroInput{ { 2.0f, 4.0f, 6.0f, 1.0e-6f } };
    const auto nearZeroResult =
        cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            nearZeroState, nearZeroInput);
    const std::array<float,
                     cxbx::nv2a::PgraphFixedFunctionScreenComponentCount>
        expectedNearZeroScreen{ 12.0f, -16.0f, 6.0f };
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphFixedFunctionScreenComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(
               nearZeroResult.screenPosition[component],
               std::bit_cast<std::uint32_t>(
                   expectedNearZeroScreen[component]),
               "near-zero fixed-function screen position"))
        {
            return 1;
        }
    }
    if(!ExpectFloatBits(
           nearZeroResult.inverseW, 0x3F800000u,
           "near-zero fixed-function inverse w"))
    {
        return 1;
    }

    const cxbx::nv2a::PgraphFixedFunctionTransformInput
        negativeWInput{ { 2.0f, 4.0f, 6.0f, -2.0f } };
    const auto negativeWResult =
        cxbx::nv2a::TransformPgraphFixedFunctionPosition(
            PgraphTransformState{}, negativeWInput);
    const std::array<float,
                     cxbx::nv2a::PgraphFixedFunctionScreenComponentCount>
        expectedNegativeWScreen{ -1.0f, -2.0f, -3.0f };
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphFixedFunctionScreenComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(
               negativeWResult.screenPosition[component],
               std::bit_cast<std::uint32_t>(
                   expectedNegativeWScreen[component]),
               "negative-w fixed-function screen position"))
        {
            return 1;
        }
    }
    if(!ExpectFloatBits(
           negativeWResult.inverseW, 0xBF000000u,
           "negative-w fixed-function inverse w"))
    {
        return 1;
    }

    if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state,
                   PgraphTransformMethod::SetTransformExecutionMode |
                       0xA0000003u,
                   0xFFFFFFFFu),
               "masked execution-mode method was not handled") ||
       !ExpectEqual(state.executionMode, 3, "masked execution mode") ||
       !Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformProgramStart,
                   17u),
               "program-start method was not handled") ||
       !ExpectEqual(state.programStart, 17u, "program start"))
    {
        return 1;
    }

    if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformProgramLoad,
                   0u),
               "program-load method was not handled"))
    {
        return 1;
    }
    for(std::uint32_t word = 0; word < 8; ++word)
    {
        const std::uint32_t data = 0x10203040u + word;
        if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetTransformProgram0 +
                           (word % 32u) * 4u,
                       data),
                   "program-upload method was not handled") ||
           !ExpectEqual(state.program[word], data, "program-upload word"))
        {
            return 1;
        }
    }
    if(!ExpectEqual(state.programWriteWord, 8u,
                    "program upload cursor") ||
       !ExpectEqual(state.programInstructionCount, 2u,
                    "program instruction count"))
    {
        return 1;
    }

    if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformProgramLoad,
                   cxbx::nv2a::PgraphTransformProgramInstructionCount - 1u),
               "last program-load method was not handled"))
    {
        return 1;
    }
    for(std::uint32_t word = 0;
        word < cxbx::nv2a::PgraphTransformVectorComponentCount; ++word)
    {
        if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetTransformProgram0,
                       0xA0B0C000u + word),
                   "last program word was not handled"))
        {
            return 1;
        }
    }
    const std::uint32_t finalProgramWord =
        cxbx::nv2a::PgraphTransformProgramWordCount - 1u;
    if(!ExpectEqual(state.program[finalProgramWord], 0xA0B0C003u,
                    "last stored program word") ||
       !ExpectEqual(
           state.programWriteWord,
           cxbx::nv2a::PgraphTransformProgramWordCount,
           "saturated program upload cursor") ||
       !ExpectEqual(
           state.programInstructionCount,
           cxbx::nv2a::PgraphTransformProgramInstructionCount,
           "maximum program instruction count") ||
       !Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformProgram0,
                   0xFFFFFFFFu),
               "overflow program word was not classified") ||
       !ExpectEqual(
           state.programWriteWord,
           cxbx::nv2a::PgraphTransformProgramWordCount,
           "overflow changed program upload cursor") ||
       !ExpectEqual(state.program[finalProgramWord], 0xA0B0C003u,
                    "overflow changed last program word"))
    {
        return 1;
    }

    for(std::uint32_t element = 0;
        element < cxbx::nv2a::PgraphTransformMatrixElementCount; ++element)
    {
        const std::uint32_t bits = 0x3F000000u + element * 0x00010000u;
        if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetCompositeMatrix0 +
                           element * 4u,
                       bits),
                   "composite-matrix method was not handled") ||
           !ExpectFloatBits(state.compositeMatrix[element], bits,
                            "composite-matrix element"))
        {
            return 1;
        }
    }
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphTransformVectorComponentCount;
        ++component)
    {
        const std::uint32_t offsetBits =
            0x40000000u + component * 0x00100000u;
        const std::uint32_t scaleBits =
            0x3F800000u + component * 0x00080000u;
        if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetViewportOffset0 +
                           component * 4u,
                       offsetBits),
                   "viewport-offset method was not handled") ||
           !Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetViewportScale0 +
                           component * 4u,
                       scaleBits),
                   "viewport-scale method was not handled") ||
           !ExpectFloatBits(state.viewportOffset[component], offsetBits,
                            "viewport-offset component") ||
           !ExpectFloatBits(state.viewportScale[component], scaleBits,
                            "viewport-scale component") ||
           !ExpectFloatBits(state.constants[58u * 4u + component], scaleBits,
                            "vertex program viewport scale") ||
           !ExpectFloatBits(state.constants[59u * 4u + component], offsetBits,
                            "vertex program viewport offset"))
        {
            return 1;
        }
    }

    if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformConstantLoad,
                   cxbx::nv2a::PgraphTransformConstantCount - 1u),
               "last constant-load method was not handled"))
    {
        return 1;
    }
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphTransformVectorComponentCount;
        ++component)
    {
        const std::uint32_t bits =
            0xBF800000u + component * 0x00010000u;
        if(!Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                       state,
                       PgraphTransformMethod::SetTransformConstant0,
                       bits),
                   "constant-upload method was not handled") ||
           !ExpectFloatBits(
               state.constants[cxbx::nv2a::PgraphTransformConstantComponentCount -
                               cxbx::nv2a::PgraphTransformVectorComponentCount +
                               component],
               bits, "constant-upload component"))
        {
            return 1;
        }
    }
    const std::uint32_t finalConstantComponent =
        cxbx::nv2a::PgraphTransformConstantComponentCount - 1u;
    if(!ExpectEqual(
           state.constantWriteComponent,
           cxbx::nv2a::PgraphTransformConstantComponentCount,
           "saturated constant upload cursor") ||
       !Expect(cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, PgraphTransformMethod::SetTransformConstant0,
                   0xFFFFFFFFu),
               "overflow constant was not classified") ||
       !ExpectEqual(
           state.constantWriteComponent,
           cxbx::nv2a::PgraphTransformConstantComponentCount,
           "overflow changed constant upload cursor") ||
       !ExpectFloatBits(state.constants[finalConstantComponent],
                        0xBF830000u,
                        "overflow changed last constant component"))
    {
        return 1;
    }

    const std::array<float,
                     cxbx::nv2a::PgraphTransformVectorComponentCount>
        directConstant{ 1.25f, -2.5f, 3.75f, -4.0f };
    if(!Expect(cxbx::nv2a::SetPgraphTransformConstant(
                   state, 37u, directConstant),
               "direct transform constant was rejected"))
    {
        return 1;
    }
    for(std::uint32_t component = 0;
        component < cxbx::nv2a::PgraphTransformVectorComponentCount;
        ++component)
    {
        if(!ExpectFloatBits(
               state.constants[37u * cxbx::nv2a::PgraphTransformVectorComponentCount +
                               component],
               std::bit_cast<std::uint32_t>(directConstant[component]),
               "direct transform constant component"))
        {
            return 1;
        }
    }
    if(!Expect(!cxbx::nv2a::SetPgraphTransformConstant(
                   state,
                   cxbx::nv2a::PgraphTransformConstantCount,
                   directConstant),
               "out-of-range direct transform constant was accepted"))
    {
        return 1;
    }

    const PgraphTransformState beforeUnknown = state;
    if(!Expect(!cxbx::nv2a::ApplyPgraphTransformMethod(
                   state, 0x00000440u, 0xFFFFFFFFu),
               "unknown projection method was handled") ||
       !Expect(!cxbx::nv2a::ApplyPgraphTransformMethod(
                   state,
                   PgraphTransformMethod::SetTransformExecutionMode + 4u,
                   0xFFFFFFFFu),
               "execution-mode method hole was handled") ||
       !ExpectEqual(state.executionMode, beforeUnknown.executionMode,
                    "unknown method changed execution mode") ||
       !ExpectEqual(state.programWriteWord,
                    beforeUnknown.programWriteWord,
                    "unknown method changed program cursor") ||
       !ExpectFloatBits(state.viewportOffset[0],
                        std::bit_cast<std::uint32_t>(
                            beforeUnknown.viewportOffset[0]),
                        "unknown method changed viewport offset"))
    {
        return 1;
    }

    return 0;
}
