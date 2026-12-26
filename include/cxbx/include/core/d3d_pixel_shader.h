#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace cxbx::d3d
{

inline constexpr std::size_t XboxPixelShaderDefinitionWords = 60;
using XboxPixelShaderDefinition =
    std::array<std::uint32_t, XboxPixelShaderDefinitionWords>;

enum class PixelShaderFallback
{
    Texture,
    TextureModulate,
    TextureModulate2X,
    DualTextureModulate2X,
    TextureModulate2XStage3,
};

inline constexpr const char* PixelShaderFallbackName(PixelShaderFallback fallback) noexcept
{
    switch(fallback)
    {
        case PixelShaderFallback::Texture:
            return "texture";
        case PixelShaderFallback::TextureModulate:
            return "texture_modulate";
        case PixelShaderFallback::TextureModulate2X:
            return "texture_modulate2x";
        case PixelShaderFallback::DualTextureModulate2X:
            return "dual_texture_modulate2x";
        case PixelShaderFallback::TextureModulate2XStage3:
            return "texture_modulate2x_stage3";
    }
    return "texture_modulate";
}

inline constexpr std::uint32_t PixelShaderTextureMode(
    const XboxPixelShaderDefinition& definition, unsigned int stage) noexcept
{
    constexpr std::array<unsigned int, 4> Shifts = { 0, 5, 10, 15 };
    return stage < Shifts.size() ? (definition[54] >> Shifts[stage]) & 0x1Fu : 0;
}

// Bump and dependent texture modes on stages 1-3 consume an earlier texture
// register. Stage 1 always consumes t0; the Xbox PSInputTexture field selects
// the source for stages 2 and 3. PSInputTexture is dword 56 of the XDK
// D3DPIXELSHADERDEF (PSDotMapping occupies 55).
inline constexpr unsigned int PixelShaderInputTexture(
    const XboxPixelShaderDefinition& definition, unsigned int stage) noexcept
{
    if(stage == 1)
    {
        return 0;
    }
    if(stage == 2)
    {
        return static_cast<unsigned int>((definition[56] >> 16) & 0x03u);
    }
    if(stage == 3)
    {
        return static_cast<unsigned int>((definition[56] >> 20) & 0x03u);
    }
    return 0;
}

inline constexpr std::uint32_t PixelShaderInputRegister(std::uint32_t input,
                                                        unsigned int operand) noexcept
{
    return operand < 4 ? (input >> ((3u - operand) * 8u)) & 0x0Fu : 0;
}

inline constexpr bool PixelShaderStageUsesRegister(
    const XboxPixelShaderDefinition& definition, unsigned int stage,
    std::uint32_t registerIndex) noexcept
{
    if(stage >= 8)
    {
        return false;
    }
    const std::uint32_t rgbInputs = definition[34 + stage];
    const std::uint32_t alphaInputs = definition[stage];
    for(unsigned int operand = 0; operand < 4; ++operand)
    {
        if(PixelShaderInputRegister(rgbInputs, operand) == registerIndex ||
           PixelShaderInputRegister(alphaInputs, operand) == registerIndex)
        {
            return true;
        }
    }
    return false;
}

inline constexpr PixelShaderFallback ClassifyPixelShaderFallback(
    const XboxPixelShaderDefinition& definition) noexcept
{
    constexpr std::uint32_t RegisterT0 = 8;
    constexpr std::uint32_t RegisterT1 = 9;
    constexpr std::uint32_t RegisterT3 = 11;
    constexpr std::uint32_t RegisterR0 = 12;
    constexpr std::uint32_t RegisterR1 = 13;

    const unsigned int combinerCount =
        static_cast<unsigned int>((definition[53] & 0x0Fu) > 8u
                                      ? 8u
                                      : (definition[53] & 0x0Fu));

    bool usesT1 = false;
    bool usesT3 = false;
    bool doublesTextureDiffuse = false;
    for(unsigned int stage = 0; stage < combinerCount; ++stage)
    {
        usesT1 = usesT1 || PixelShaderStageUsesRegister(definition, stage, RegisterT1);
        usesT3 = usesT3 || PixelShaderStageUsesRegister(definition, stage, RegisterT3);

        const std::uint32_t rgbInputs = definition[34 + stage];
        const std::uint32_t rgbOutput = definition[45 + stage];
        const bool multipliesTextureByLighting =
            PixelShaderInputRegister(rgbInputs, 0) == RegisterT0 &&
            PixelShaderInputRegister(rgbInputs, 1) == RegisterR1 &&
            ((rgbOutput >> 4) & 0x0Fu) == RegisterR0;
        const bool shiftsLeftOnce = ((rgbOutput >> 12) & 0x38u) == 0x10u;
        doublesTextureDiffuse = doublesTextureDiffuse ||
                                (multipliesTextureByLighting && shiftsLeftOnce);
    }

    if(PixelShaderTextureMode(definition, 1) != 0 && usesT1)
    {
        return PixelShaderFallback::DualTextureModulate2X;
    }
    if(PixelShaderTextureMode(definition, 3) != 0 && usesT3)
    {
        return PixelShaderFallback::TextureModulate2XStage3;
    }

    if(combinerCount != 0)
    {
        const std::uint32_t rgbInputs = definition[34];
        const std::uint32_t rgbOutput = definition[45];
        const bool selectsTexture =
            PixelShaderInputRegister(rgbInputs, 0) == RegisterT0 &&
            ((rgbInputs >> 16) & 0xFFu) == 0x20u &&
            ((rgbOutput >> 4) & 0x0Fu) == RegisterR0;
        if(selectsTexture)
        {
            return PixelShaderFallback::Texture;
        }
    }

    return doublesTextureDiffuse ? PixelShaderFallback::TextureModulate2X
                                 : PixelShaderFallback::TextureModulate;
}

// XDK 5849 D3DSIMPLERENDERSTATEENCODE pixel-shader methods carry one
// D3DPIXELSHADERDEF dword each; PSTextureModes (dword 54) is a separate
// render state with its own SetRenderState_PSTextureModes entry point.
inline constexpr int PixelShaderSimpleMethodWord(std::uint32_t method) noexcept
{
    if(method >= 0x00040260u && method <= 0x0004027Cu && (method & 3u) == 0)
        return static_cast<int>((method - 0x00040260u) / 4u);
    if(method >= 0x00040A60u && method <= 0x00040A7Cu && (method & 3u) == 0)
        return 10 + static_cast<int>((method - 0x00040A60u) / 4u);
    if(method >= 0x00040A80u && method <= 0x00040A9Cu && (method & 3u) == 0)
        return 18 + static_cast<int>((method - 0x00040A80u) / 4u);
    if(method >= 0x00040AA0u && method <= 0x00040ABCu && (method & 3u) == 0)
        return 26 + static_cast<int>((method - 0x00040AA0u) / 4u);
    if(method >= 0x00040AC0u && method <= 0x00040ADCu && (method & 3u) == 0)
        return 34 + static_cast<int>((method - 0x00040AC0u) / 4u);
    if(method >= 0x00041E40u && method <= 0x00041E5Cu && (method & 3u) == 0)
        return 45 + static_cast<int>((method - 0x00041E40u) / 4u);
    switch(method)
    {
        case 0x00040288u: return 8;
        case 0x0004028Cu: return 9;
        case 0x000417F8u: return 42;
        case 0x00041E20u: return 43;
        case 0x00041E24u: return 44;
        case 0x00041E60u: return 53;
        case 0x00041E74u: return 55;
        case 0x00041E78u: return 56;
        default: return -1;
    }
}

} // namespace cxbx::d3d
