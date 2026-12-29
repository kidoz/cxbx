#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace cxbx::nv2a
{

struct PgraphRenderStateMethod final
{
    static constexpr std::uint32_t SetColorMaterial = 0x0298u;
    static constexpr std::uint32_t SetLightingEnable = 0x0314u;
    static constexpr std::uint32_t SetNormalizationEnable = 0x03A4u;
    static constexpr std::uint32_t SetMaterialEmission = 0x03A8u;
    static constexpr std::uint32_t SetLightEnableMask = 0x03BCu;
    static constexpr std::uint32_t SetInverseModelViewMatrix0 = 0x0580u;
    static constexpr std::uint32_t SetSceneAmbientColor = 0x0A10u;
    static constexpr std::uint32_t SetLightAmbientColor = 0x1000u;
    static constexpr std::uint32_t SetLightDiffuseColor = 0x100Cu;
    static constexpr std::uint32_t SetLightInfiniteDirection = 0x1034u;
    static constexpr std::uint32_t SetFogMode = 0x029Cu;
    static constexpr std::uint32_t SetFogGenMode = 0x02A0u;
    static constexpr std::uint32_t SetFogEnable = 0x02A4u;
    static constexpr std::uint32_t SetFogColor = 0x02A8u;
    static constexpr std::uint32_t SetWindowClipType = 0x02B4u;
    static constexpr std::uint32_t SetWindowClipHorizontal = 0x02C0u;
    static constexpr std::uint32_t SetWindowClipVertical = 0x02E0u;
    static constexpr std::uint32_t SetFogBias = 0x09C0u;
    static constexpr std::uint32_t SetFogScale = 0x09C4u;
    static constexpr std::uint32_t SetAlphaTestEnable = 0x0300u;
    static constexpr std::uint32_t SetBlendEnable = 0x0304u;
    static constexpr std::uint32_t SetCullFaceEnable = 0x0308u;
    static constexpr std::uint32_t SetCullFace = 0x039Cu;
    static constexpr std::uint32_t SetFrontFace = 0x03A0u;
    static constexpr std::uint32_t SetDepthTestEnable = 0x030Cu;
    static constexpr std::uint32_t SetStencilTestEnable = 0x032Cu;
    static constexpr std::uint32_t SetAlphaFunc = 0x033Cu;
    static constexpr std::uint32_t SetAlphaRef = 0x0340u;
    static constexpr std::uint32_t SetBlendSourceFactor = 0x0344u;
    static constexpr std::uint32_t SetBlendDestinationFactor = 0x0348u;
    static constexpr std::uint32_t SetBlendEquation = 0x0350u;
    static constexpr std::uint32_t SetDepthFunc = 0x0354u;
    static constexpr std::uint32_t SetColorMask = 0x0358u;
    static constexpr std::uint32_t SetDepthMask = 0x035Cu;
    static constexpr std::uint32_t SetStencilMask = 0x0360u;
    static constexpr std::uint32_t SetStencilFunc = 0x0364u;
    static constexpr std::uint32_t SetStencilFuncRef = 0x0368u;
    static constexpr std::uint32_t SetStencilFuncMask = 0x036Cu;
    static constexpr std::uint32_t SetStencilOpFail = 0x0370u;
    static constexpr std::uint32_t SetStencilOpZFail = 0x0374u;
    static constexpr std::uint32_t SetStencilOpZPass = 0x0378u;
    static constexpr std::uint32_t SetPolyOffsetPointEnable = 0x0330u;
    static constexpr std::uint32_t SetPolyOffsetLineEnable = 0x0334u;
    static constexpr std::uint32_t SetPolyOffsetFillEnable = 0x0338u;
    static constexpr std::uint32_t SetBlendColor = 0x034Cu;
    static constexpr std::uint32_t SetPolygonOffsetScaleFactor = 0x0384u;
    static constexpr std::uint32_t SetPolygonOffsetBias = 0x0388u;
    static constexpr std::uint32_t SetZMinMaxControl = 0x1D78u;
    static constexpr std::uint32_t SetColorClearValue = 0x1D90u;
};

struct PgraphLightingState
{
    using Vector = std::array<float, 3>;
    struct Light
    {
        Vector ambient{}, diffuse{}, direction{}, unitDirection{};
    };
    bool enabled = false;
    bool normalize = false;
    std::uint32_t mask = 0;
    std::uint32_t colorMaterial = 0;
    Vector ambient{}, emission{};
    std::array<float, 12> inverseModelView{};
    std::array<Light, 8> lights{};

    // Both ambient and diffuse come from vertex color. Leave other
    // material sources and local/spot lights on the unlit path.
    bool UsesDirectionalLights() const noexcept
    {
        return enabled && (colorMaterial & 0x3Fu) == 0x14u &&
               (mask & 0x5555u) != 0 && (mask & 0xAAAAu) == 0;
    }

    std::uint32_t Shade(const std::array<float, 4>& normal, std::uint32_t color) const noexcept;
};

// A write to slot zero broadcasts to every window. A single scissor can
// represent an inclusive range shared by all windows on the same axis.
struct PgraphWindowClip
{
    static constexpr std::uint32_t Full = 0x0FFF0000u;
    std::uint32_t horizontal = Full;
    std::uint32_t vertical = Full;
    bool exclusive = false;

    void Intersect(int& left, int& top, int& right, int& bottom) const noexcept
    {
        if(!exclusive)
        {
            left = (std::max)(left, int(horizontal & 0xFFFu));
            top = (std::max)(top, int(vertical & 0xFFFu));
            right = (std::min)(right, int((horizontal >> 16u) & 0xFFFu) + 1);
            bottom = (std::min)(bottom, int((vertical >> 16u) & 0xFFFu) + 1);
        }
    }
};

struct PgraphRenderState
{
    PgraphWindowClip windowClip{};
    PgraphLightingState lighting{};
    bool fogEnable = false;
    std::uint32_t fogMode = 0;
    std::uint32_t fogGenMode = 0;
    std::uint32_t fogColor = 0;
    float fogBias = 0;
    float fogScale = 0;
    bool depthTest = false;
    bool cullEnable = false;
    std::uint32_t cullFace = 0x0405u;
    std::uint32_t frontFace = 0x0901u;
    bool depthWrite = true;
    std::uint32_t colorWriteMask = 0xFu;
    std::uint32_t depthFunc = 0x0201u;
    bool alphaTest = false;
    std::uint32_t alphaFunc = 0x0207u;
    std::uint32_t alphaRef = 0;
    bool blendEnable = false;
    std::uint32_t blendSourceFactor = 0x0001u;
    std::uint32_t blendDestinationFactor = 0;
    std::uint32_t blendEquation = 0x8006u;
    bool stencilTest = false;
    std::uint32_t stencilFunc = 0x0207u;
    std::uint32_t stencilRef = 0;
    std::uint32_t stencilFuncMask = 0xFFu;
    std::uint32_t stencilMask = 0xFFu;
    std::uint32_t stencilOpFail = 0x1E00u;
    std::uint32_t stencilOpZFail = 0x1E00u;
    std::uint32_t stencilOpZPass = 0x1E00u;
    bool polyOffsetPoint = false;
    bool polyOffsetLine = false;
    bool polyOffsetFill = false;
    std::uint32_t blendColor = 0;
    std::uint32_t polygonOffsetScaleFactor = 0;
    std::uint32_t polygonOffsetBias = 0;
    std::uint32_t zMinMaxControl = 0;
    std::uint32_t colorClearValue = 0;
};

// The final combiner can read FOG.a even when distance fog is off.
// In that case the interpolated color must retain its full weight.
inline float DistanceFogFactor(const PgraphRenderState& state, float distance)
{
    if(!state.fogEnable)
    {
        return 1.0f;
    }
    if(state.fogGenMode != 1u && state.fogGenMode != 2u)
    {
        return 0.0f;
    }
    const float scaled = state.fogScale * distance;
    switch(state.fogMode)
    {
        case 0x2601u:
            return std::clamp(state.fogBias - 1.0f + scaled, 0.0f, 1.0f);
        // NV097 exponential modes encode the density in the scale
        // register and use a bias of 1.5 for full visibility at zero.
        case 0x0800u:
            return std::clamp(state.fogBias - 1.5f + std::exp2(16.0f * scaled), 0.0f, 1.0f);
        case 0x0801u:
            return std::clamp(state.fogBias - 1.5f + std::exp2(-32.0f * scaled * scaled), 0.0f, 1.0f);
        default:
            return 0.0f;
    }
}

[[nodiscard]] bool ApplyPgraphRenderStateMethod(
    PgraphRenderState& state, std::uint32_t method,
    std::uint32_t data) noexcept;

} // namespace cxbx::nv2a
