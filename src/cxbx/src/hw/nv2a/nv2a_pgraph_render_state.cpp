#include "hw/nv2a_pgraph_render_state.h"

#include <bit>
#include <cmath>

namespace cxbx::nv2a
{

namespace
{

constexpr std::uint32_t MethodMask = 0x1FFCu;
constexpr std::uint32_t StencilValueMask = 0xFFu;

using Vector = PgraphLightingState::Vector;

Vector UnitVector(Vector value) noexcept
{
    const float length = std::sqrt(value[0] * value[0] + value[1] * value[1] + value[2] * value[2]);
    if(length > 0.0f)
        for(auto& component : value)
            component /= length;
    return value;
}

bool ApplyLightingMethod(PgraphLightingState& state, std::uint32_t method, std::uint32_t data) noexcept
{
    using M = PgraphRenderStateMethod;
    switch(method)
    {
        case M::SetLightingEnable: state.enabled = data != 0; return true;
        case M::SetNormalizationEnable: state.normalize = data != 0; return true;
        case M::SetLightEnableMask: state.mask = data & 0xFFFFu; return true;
        case M::SetColorMaterial: state.colorMaterial = data; return true;
    }
    const auto store = [&](std::uint32_t base, auto& values)
    {
        const auto i = (method - base) / 4;
        if(i >= values.size())
            return false;
        values[i] = std::bit_cast<float>(data);
        return true;
    };
    const auto index = (method - M::SetLightAmbientColor) / 0x80u;
    if(index >= state.lights.size())
        return store(M::SetInverseModelViewMatrix0, state.inverseModelView) ||
               store(M::SetSceneAmbientColor, state.ambient) ||
               store(M::SetMaterialEmission, state.emission);

    auto& light = state.lights[index];
    const auto offset = index * 0x80u;
    if(store(M::SetLightInfiniteDirection + offset, light.direction))
    {
        light.unitDirection = UnitVector(light.direction);
        return true;
    }
    return store(M::SetLightAmbientColor + offset, light.ambient) ||
           store(M::SetLightDiffuseColor + offset, light.diffuse);
}

} // namespace

std::uint32_t PgraphLightingState::Shade(const std::array<float, 4>& normal, std::uint32_t color) const noexcept
{
    Vector eye{};
    for(unsigned i = 0; i < 3; ++i)
    {
        const auto* column = inverseModelView.data() + i * 4;
        eye[i] = normal[0] * column[0] + normal[1] * column[1] + normal[2] * column[2];
    }
    if(normalize)
        eye = UnitVector(eye);
    // With vertex ambient and material emission, Kelvin uses the scene
    // register as the base and the emission register as a vertex multiplier.
    Vector sum = emission;
    for(unsigned i = 0, active = mask & 0xFFFFu; active; ++i, active >>= 2u)
    {
        if((active & 3u) != 1u)
            continue;
        const auto& light = lights[i];
        const auto& d = light.unitDirection;
        const float cosine = std::max(0.0f, eye[0] * d[0] + eye[1] * d[1] + eye[2] * d[2]);
        for(unsigned j = 0; j < 3; ++j)
            sum[j] += light.ambient[j] + cosine * light.diffuse[j];
    }
    std::uint32_t result = color & 0xFF000000u;
    for(unsigned i = 0; i < 3; ++i)
    {
        const unsigned shift = 16 - i * 8;
        const float value = ((color >> shift) & 255u) * sum[i] + ambient[i] * 255.0f;
        const auto channel = std::min(255.0f, std::max(0.0f, value));
        result |= static_cast<std::uint32_t>(channel + 0.5f) << shift;
    }
    return result;
}

bool ApplyPgraphRenderStateMethod(
    PgraphRenderState& state, std::uint32_t method,
    std::uint32_t data) noexcept
{
    using M = PgraphRenderStateMethod;
    const auto offset = method & MethodMask;
    if(offset >= M::SetWindowClipHorizontal && offset < M::SetWindowClipVertical + 32)
    {
        const bool horizontal = offset < M::SetWindowClipVertical;
        auto& range = horizontal ? state.windowClip.horizontal : state.windowClip.vertical;
        const auto first = horizontal ? M::SetWindowClipHorizontal : M::SetWindowClipVertical;
        // Distinct windows need a union. Do not cut off the later windows
        // by applying the first one's limits to the whole draw.
        range = offset == first || range == data ? data : PgraphWindowClip::Full;
        return true;
    }
    switch(offset)
    {
        case M::SetWindowClipType:
            state.windowClip.exclusive = (data & 1u) != 0;
            break;
        case PgraphRenderStateMethod::SetFogMode:
            state.fogMode = data;
            break;
        case PgraphRenderStateMethod::SetFogGenMode:
            state.fogGenMode = data;
            break;
        case PgraphRenderStateMethod::SetFogEnable:
            state.fogEnable = data != 0;
            break;
        case PgraphRenderStateMethod::SetFogColor:
            // Kelvin stores red in the low byte, the host uses ARGB.
            state.fogColor = ((data & 0xFFu) << 16u) | (data & 0xFF00u) | ((data >> 16u) & 0xFFu);
            break;
        case PgraphRenderStateMethod::SetFogBias:
            state.fogBias = std::bit_cast<float>(data);
            break;
        case PgraphRenderStateMethod::SetFogScale:
            state.fogScale = std::bit_cast<float>(data);
            break;
        case PgraphRenderStateMethod::SetAlphaTestEnable:
            state.alphaTest = data != 0;
            break;
        case PgraphRenderStateMethod::SetAlphaFunc:
            state.alphaFunc = data;
            break;
        case PgraphRenderStateMethod::SetAlphaRef:
            state.alphaRef = data & StencilValueMask;
            break;
        case PgraphRenderStateMethod::SetDepthTestEnable:
            state.depthTest = data != 0;
            break;
        case PgraphRenderStateMethod::SetDepthFunc:
            state.depthFunc = data;
            break;
        case PgraphRenderStateMethod::SetColorMask:
            // Kelvin enables BGRA channels in separate bytes. Pack RGBA
            // into the four low bits used by the renderer.
            state.colorWriteMask = ((data >> 16u) & 1u) |
                                   (((data >> 8u) & 1u) << 1u) |
                                   ((data & 1u) << 2u) |
                                   (((data >> 24u) & 1u) << 3u);
            break;
        case PgraphRenderStateMethod::SetDepthMask:
            state.depthWrite = data != 0;
            break;
        case PgraphRenderStateMethod::SetBlendEnable:
            state.blendEnable = data != 0;
            break;
        case PgraphRenderStateMethod::SetCullFaceEnable:
            state.cullEnable = data != 0;
            break;
        case PgraphRenderStateMethod::SetCullFace:
            state.cullFace = data;
            break;
        case PgraphRenderStateMethod::SetFrontFace:
            state.frontFace = data;
            break;
        case PgraphRenderStateMethod::SetBlendSourceFactor:
            state.blendSourceFactor = data;
            break;
        case PgraphRenderStateMethod::SetBlendDestinationFactor:
            state.blendDestinationFactor = data;
            break;
        case PgraphRenderStateMethod::SetBlendEquation:
            state.blendEquation = data;
            break;
        case PgraphRenderStateMethod::SetStencilTestEnable:
            state.stencilTest = data != 0;
            break;
        case PgraphRenderStateMethod::SetStencilMask:
            state.stencilMask = data & StencilValueMask;
            break;
        case PgraphRenderStateMethod::SetStencilFunc:
            state.stencilFunc = data;
            break;
        case PgraphRenderStateMethod::SetStencilFuncRef:
            state.stencilRef = data & StencilValueMask;
            break;
        case PgraphRenderStateMethod::SetStencilFuncMask:
            state.stencilFuncMask = data & StencilValueMask;
            break;
        case PgraphRenderStateMethod::SetStencilOpFail:
            state.stencilOpFail = data;
            break;
        case PgraphRenderStateMethod::SetStencilOpZFail:
            state.stencilOpZFail = data;
            break;
        case PgraphRenderStateMethod::SetStencilOpZPass:
            state.stencilOpZPass = data;
            break;
        case PgraphRenderStateMethod::SetPolyOffsetPointEnable:
            state.polyOffsetPoint = data != 0;
            break;
        case PgraphRenderStateMethod::SetPolyOffsetLineEnable:
            state.polyOffsetLine = data != 0;
            break;
        case PgraphRenderStateMethod::SetPolyOffsetFillEnable:
            state.polyOffsetFill = data != 0;
            break;
        case PgraphRenderStateMethod::SetBlendColor:
            state.blendColor = data;
            break;
        case PgraphRenderStateMethod::SetPolygonOffsetScaleFactor:
            state.polygonOffsetScaleFactor = data;
            break;
        case PgraphRenderStateMethod::SetPolygonOffsetBias:
            state.polygonOffsetBias = data;
            break;
        case PgraphRenderStateMethod::SetZMinMaxControl:
            state.zMinMaxControl = data;
            break;
        case PgraphRenderStateMethod::SetColorClearValue:
            state.colorClearValue = data;
            break;
        default:
            return ApplyLightingMethod(state.lighting, method & MethodMask, data);
    }

    return true;
}

} // namespace cxbx::nv2a
