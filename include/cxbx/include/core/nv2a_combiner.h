// SPDX-License-Identifier: MIT
#ifndef CXBX_NV2A_COMBINER_H
#define CXBX_NV2A_COMBINER_H

#include "core/nv2a_raster.h"
#include "hw/nv2a_pgraph_combiner_state.h"

#include <array>
#include <cstdint>

namespace cxbx::nv2a
{
enum class CombinerMode
{
    Generic,
    Diffuse,
    Texture,
    Modulate,
    Modulate2X,
    SpecularModulate,
    AddTextures,
    MaskedModulate,
};

// Immutable inputs for pixel evaluation once a draw has been prepared.
struct RasterCombiner
{
    PgraphCombinerStageState stage;
    std::uint32_t control{};
    CombinerMode mode{};
    std::uint32_t addTextureFactor{};
    std::uint32_t finalCw0{}, finalCw1{};
    bool finalEnabled{};
};

using CombinerTextures = std::array<std::uint32_t, 4>;

inline CombinerMode ClassifyCombiner(const PgraphCombinerState& State)
{
    const auto& A = State.stages[0];
    const auto& B = State.stages[1];
    const auto& C = State.stages[2];
    // Match all live inputs and destinations before folding register
    // stages. Inputs whose products are discarded do not affect R0/R1.
    if((State.control & 0xFFu) == 3 &&
       A.colorIcw == 0x08200000u && A.alphaIcw == 0x18200000u &&
       B.colorIcw == 0x0C202009u && B.alphaIcw == 0x1C190000u &&
       C.colorIcw == 0x0C200000u && C.alphaIcw == 0x1C110000u &&
       A.colorOcw == 0xC00 && A.alphaOcw == 0xC00 &&
       B.colorOcw == 0xC00 && B.alphaOcw == 0xC00 &&
       C.colorOcw == 0xC00 && C.alphaOcw == 0xC00)
    {
        return CombinerMode::AddTextures;
    }
    if((State.control & 0xFFu) == 2 &&
       A.colorIcw == 0x0520090Au && A.colorOcw == 0xC00 &&
       A.alphaIcw == 0x18143030u && A.alphaOcw == 0x100C0 &&
       B.colorIcw == 0x0C1C0408u && B.colorOcw == 0x10C00 && B.alphaOcw == 0)
    {
        return CombinerMode::SpecularModulate;
    }
    if((State.control & 0x1FFu) == 0x103 &&
       A.colorIcw == 0x08040809u && A.colorOcw == 0x100CD &&
       A.alphaIcw == 0x18140A30u && A.alphaOcw == 0xDC &&
       B.colorIcw == 0x00000D15u && B.colorOcw == 0x4D00 && B.alphaOcw == 0 &&
       C.colorIcw == 0x0D05200Cu && C.colorOcw == 0xC00 &&
       C.alphaIcw == 0x1D301010u && C.alphaOcw == 0x100D0 &&
       IsPgraphFinalCombinerComplete(State) &&
       State.finalCombinerCw0 == 0x13010C00u && State.finalCombinerCw1 == 0x00101D00u)
    {
        return CombinerMode::MaskedModulate;
    }
    // AB = texture0 * primary, with only the scaled AB output routed
    // to R0. CD is discarded regardless of its input selectors.
    if((State.control & 0xFFu) == 1u &&
       (A.colorIcw >> 16u) == 0x0804 &&
       (A.alphaIcw >> 16u) == 0x1814 &&
       A.colorOcw == 0x000100C0u &&
       A.alphaOcw == 0x000100C0u)
    {
        return CombinerMode::Modulate2X;
    }
    if((State.control & 0xFFu) != 1u ||
       A.colorOcw != 0x00000C00u ||
       A.alphaOcw != 0x00000C00u)
    {
        return CombinerMode::Generic;
    }
    if(A.colorIcw == 0x00002004u &&
       A.alphaIcw == 0x00002014u)
    {
        return CombinerMode::Diffuse;
    }
    if(A.colorIcw == 0x08200000u &&
       A.alphaIcw == 0x18200000u)
    {
        return CombinerMode::Texture;
    }
    if(A.colorIcw == 0x08040000u &&
       A.alphaIcw == 0x18140000u)
    {
        return CombinerMode::Modulate;
    }
    return CombinerMode::Generic;
}

inline RasterCombiner PrepareCombiner(const PgraphCombinerState& state)
{
    return { state.stages[0], state.control, ClassifyCombiner(state),
             (state.control & 0x1000u) ? state.stages[2].factor0 : state.stages[0].factor0,
             state.finalCombinerCw0, state.finalCombinerCw1,
             IsPgraphFinalCombinerComplete(state) &&
                 !IsFinalCombinerPassthroughR0(state.finalCombinerCw0, state.finalCombinerCw1) };
}

inline int CombinerSource(std::uint32_t Input, int Component, bool Alpha,
                          std::uint32_t Diffuse, const CombinerTextures& Textures,
                          std::uint32_t Factor0, std::uint32_t Factor1, std::uint32_t R0)
{
    const std::uint32_t Register = Input & 0x0Fu;
    std::uint32_t Value = 0;
    switch(Register)
    {
        case 0x01: Value = Factor0; break;
        case 0x02: Value = Factor1; break;
        case 0x04: Value = Diffuse; break;
        case 0x08:
        case 0x09:
        case 0x0A:
        case 0x0B: Value = Textures[Register - 0x08]; break;
        case 0x0C: Value = R0; break;
        default: break;
    }

    unsigned Shift = 0;
    if(Alpha)
    {
        Shift = (Input & 0x10u) != 0 ? 24 : 0;
    }
    else if((Input & 0x10u) != 0)
    {
        Shift = 24;
    }
    else
    {
        Shift = Component == 0 ? 16 : (Component == 1 ? 8 : 0);
    }
    int Channel = static_cast<int>((Value >> Shift) & 0xFFu);

    switch(Input & 0xE0u)
    {
        case 0x20: return 255 - Channel;
        case 0x40: return Channel * 2 - 255;
        case 0x60: return 255 - Channel * 2;
        case 0x80: return Channel - 128;
        case 0xA0: return 128 - Channel;
        case 0xC0: return Channel;
        case 0xE0: return -Channel;
        default: return Channel;
    }
}

inline int RunCombinerChannel(std::uint32_t Icw, std::uint32_t Ocw, int Component, bool Alpha,
                              std::uint32_t Diffuse, const CombinerTextures& Textures,
                              std::uint32_t Factor0, std::uint32_t Factor1, std::uint32_t R0)
{
    const std::uint32_t AInput = (Icw >> 24u) & 0xFFu;
    const std::uint32_t BInput = (Icw >> 16u) & 0xFFu;
    const std::uint32_t CInput = (Icw >> 8u) & 0xFFu;
    const std::uint32_t DInput = Icw & 0xFFu;
    const int A = CombinerSource(AInput, Component, Alpha, Diffuse, Textures,
                                 Factor0, Factor1, R0);
    const int B = CombinerSource(BInput, Component, Alpha, Diffuse, Textures,
                                 Factor0, Factor1, R0);
    const int C = CombinerSource(CInput, Component, Alpha, Diffuse, Textures,
                                 Factor0, Factor1, R0);
    const int D = CombinerSource(DInput, Component, Alpha, Diffuse, Textures,
                                 Factor0, Factor1, R0);
    const int AB = (A * B) / 255;
    const int CD = (C * D) / 255;
    const int Previous = static_cast<int>(
        (R0 >> (Alpha ? 24u : (Component == 0 ? 16u : (Component == 1 ? 8u : 0u)))) &
        0xFFu);
    return SelectRegisterCombinerOutput(
        AB, CD, Ocw, Previous);
}

inline std::uint32_t RunStage0Combiner(const RasterCombiner& program, bool hasTexture,
                                       std::uint32_t Diffuse, const CombinerTextures& Textures)
{
    const std::uint32_t Texture = Textures[0];
    switch(program.mode)
    {
        case CombinerMode::Diffuse:
            return Diffuse;
        case CombinerMode::Texture:
            return Texture;
        case CombinerMode::Modulate2X:
            return ScaleArgb2(ModulateArgb(Diffuse, Texture));
        case CombinerMode::Modulate:
        {
            return ModulateArgb(Diffuse, Texture);
        }
        default:
            break;
    }

    if((program.control & 0xFFu) == 0)
    {
        if(!hasTexture)
        {
            return Diffuse;
        }
        return ModulateArgb(Diffuse, Texture);
    }

    std::uint32_t R0 = hasTexture ? (Texture & 0xFF000000u) : 0xFF000000u;
    const int R = RunCombinerChannel(program.stage.colorIcw,
                                     program.stage.colorOcw, 0, false,
                                     Diffuse, Textures, program.stage.factor0,
                                     program.stage.factor1, R0);
    const int G = RunCombinerChannel(program.stage.colorIcw,
                                     program.stage.colorOcw, 1, false,
                                     Diffuse, Textures, program.stage.factor0,
                                     program.stage.factor1, R0);
    const int B = RunCombinerChannel(program.stage.colorIcw,
                                     program.stage.colorOcw, 2, false,
                                     Diffuse, Textures, program.stage.factor0,
                                     program.stage.factor1, R0);
    R0 = (R0 & 0xFF000000u) | (static_cast<std::uint32_t>(R) << 16u) |
         (static_cast<std::uint32_t>(G) << 8u) | static_cast<std::uint32_t>(B);
    const int A = RunCombinerChannel(program.stage.alphaIcw,
                                     program.stage.alphaOcw, 3, true,
                                     Diffuse, Textures, program.stage.factor0,
                                     program.stage.factor1, R0);
    return (static_cast<std::uint32_t>(A) << 24u) | (R0 & 0x00FFFFFFu);
}

inline std::uint32_t EvaluateCombiner(const RasterCombiner& program, bool hasTexture,
                                      std::uint32_t Diffuse, std::uint32_t Secondary,
                                      const CombinerTextures& Textures)
{
    std::uint32_t Color;
    if(program.mode == CombinerMode::AddTextures)
    {
        Color = CombineAddTextures(Textures[0], Textures[1], program.addTextureFactor);
    }
    else if(program.mode == CombinerMode::SpecularModulate)
    {
        Color = CombineSpecularModulate(
            Diffuse, Secondary, Textures[0], Textures[1], Textures[2]);
    }
    else if(program.mode == CombinerMode::MaskedModulate)
    {
        Color = CombineMaskedModulate(
            Diffuse, Secondary, Textures[0], Textures[1], Textures[2]);
    }
    else
    {
        Color = RunStage0Combiner(program, hasTexture, Diffuse, Textures);
    }
    // With no fog input, fog.a * constant0 + (1 - fog.a) * r0
    // passes R0 through unchanged when G also selects R0.a.
    if(program.finalEnabled && program.mode != CombinerMode::MaskedModulate &&
       !(program.finalCw0 == 0x13010C00u &&
         ((program.finalCw1 >> 8u) & 0xFFu) == 0x1Cu))
    {
        FinalCombinerRegisters Registers = {};
        Registers.constant0 = program.stage.factor0;
        Registers.constant1 = program.stage.factor1;
        Registers.primary = Diffuse;
        Registers.secondary = Secondary;
        Registers.texture0 = Textures[0];
        Registers.texture1 = Textures[1];
        Registers.texture2 = Textures[2];
        Registers.texture3 = Textures[3];
        Registers.r0 = Color;
        Color = RunFinalCombiner(
            program.finalCw0, program.finalCw1, Registers);
    }

    return Color;
}
} // namespace cxbx::nv2a

#endif // CXBX_NV2A_COMBINER_H
