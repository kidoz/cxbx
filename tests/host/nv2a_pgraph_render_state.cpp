#include "hw/nv2a_pgraph_render_state.h"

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

bool Expect(bool condition, const char* message) noexcept
{
    if(condition)
    {
        return true;
    }

    std::fprintf(stderr, "%s\n", message);
    return false;
}

} // namespace

int main() noexcept
{
    using cxbx::nv2a::PgraphRenderState;
    using cxbx::nv2a::PgraphRenderStateMethod;

    PgraphRenderState state{};
    const auto window = [&state](int expectedTop, int expectedBottom)
    {
        int left = 20, right = 620, top = 0, bottom = 480;
        state.windowClip.Intersect(left, top, right, bottom);
        return left == 20 && right == 620 && top == expectedTop && bottom == expectedBottom;
    };
    if(!Expect(window(0, 480), "default window") ||
       !ApplyPgraphRenderStateMethod(state, 0x02B4, 0) ||
       !ApplyPgraphRenderStateMethod(state, 0x02C0, 0x027F0000) ||
       !ApplyPgraphRenderStateMethod(state, 0x02E0, 0x01CF0010) ||
       !Expect(window(16, 464), "inclusive window clipped to the surface") ||
       !ApplyPgraphRenderStateMethod(state, 0x02E4, 0x01DF0000) ||
       !Expect(window(0, 480), "second window extends the range") ||
       !ApplyPgraphRenderStateMethod(state, 0x02E0, 0x01CF0010) ||
       !Expect(window(16, 464), "slot zero replaces all windows") ||
       !ApplyPgraphRenderStateMethod(state, 0x02B4, 1) ||
       !Expect(window(0, 480), "exclusive window is not an inclusive scissor"))
    {
        return 1;
    }

    if(!Expect(!state.cullEnable && state.cullFace == 0x0405u && state.frontFace == 0x0901u,
               "default face culling") ||
       !ApplyPgraphRenderStateMethod(state, 0x0308u, 1) ||
       !ApplyPgraphRenderStateMethod(state, 0x039Cu, 0x0404u) ||
       !ApplyPgraphRenderStateMethod(state, 0x03A0u, 0x0900u) ||
       !Expect(state.cullEnable && state.cullFace == 0x0404u && state.frontFace == 0x0900u,
               "front face culling") ||
       !ApplyPgraphRenderStateMethod(state, 0x039Cu, 0x0408u) ||
       !ApplyPgraphRenderStateMethod(state, 0x0308u, 0) ||
       !Expect(!state.cullEnable && state.cullFace == 0x0408u, "disabled face culling"))
        return 1;

    if(!Expect(!state.depthTest && state.depthWrite &&
                   !state.alphaTest && !state.blendEnable &&
                   !state.stencilTest,
               "render-state enable defaults are invalid") ||
       !ExpectEqual(state.depthFunc, 0x0201u, "default depth function") ||
       !ExpectEqual(state.alphaFunc, 0x0207u, "default alpha function") ||
       !ExpectEqual(state.blendSourceFactor, 0x0001u,
                    "default source blend factor") ||
       !ExpectEqual(state.blendDestinationFactor, 0,
                    "default destination blend factor") ||
       !ExpectEqual(state.blendEquation, 0x8006u,
                    "default blend equation") ||
       !ExpectEqual(state.stencilFunc, 0x0207u,
                    "default stencil function") ||
       !ExpectEqual(state.stencilFuncMask, 0xFFu,
                    "default stencil function mask") ||
       !ExpectEqual(state.stencilMask, 0xFFu,
                    "default stencil write mask") ||
       !ExpectEqual(state.stencilOpFail, 0x1E00u,
                    "default stencil fail operation") ||
       !ExpectEqual(state.stencilOpZFail, 0x1E00u,
                    "default stencil depth-fail operation") ||
       !ExpectEqual(state.stencilOpZPass, 0x1E00u,
                    "default stencil depth-pass operation"))
    {
        return 1;
    }

    if(!ExpectEqual(state.colorWriteMask, 0xFu, "default color channels") ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(state, 0x0358u, 0x01010000u) ||
       !ExpectEqual(state.colorWriteMask, 9u, "red and alpha writes") ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(state, 0x0358u, 0u) ||
       !ExpectEqual(state.colorWriteMask, 0u, "depth-only pass"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetDepthTestEnable, 1) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetDepthMask, 0) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetDepthFunc, 0x0206u) ||
       !Expect(state.depthTest && !state.depthWrite,
               "depth enable/write transitions are invalid") ||
       !ExpectEqual(state.depthFunc, 0x0206u, "depth function"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetAlphaTestEnable, 7) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetAlphaFunc, 0x0204u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetAlphaRef, 0x1234u) ||
       !Expect(state.alphaTest, "alpha-test enable transition is invalid") ||
       !ExpectEqual(state.alphaFunc, 0x0204u, "alpha function") ||
       !ExpectEqual(state.alphaRef, 0x34u, "masked alpha reference"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetBlendEnable, 1) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetBlendSourceFactor,
           0x0302u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetBlendDestinationFactor,
           0x0303u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetBlendEquation, 0x800Au) ||
       !Expect(state.blendEnable, "blend-enable transition is invalid") ||
       !ExpectEqual(state.blendSourceFactor, 0x0302u,
                    "source blend factor") ||
       !ExpectEqual(state.blendDestinationFactor, 0x0303u,
                    "destination blend factor") ||
       !ExpectEqual(state.blendEquation, 0x800Au, "blend equation"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilTestEnable, 1) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilFunc, 0x0205u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilFuncRef,
           0x12345678u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilFuncMask, 0x1357u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilMask, 0x2468u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilOpFail, 0x1E01u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilOpZFail, 0x1E02u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetStencilOpZPass, 0x1E03u) ||
       !Expect(state.stencilTest,
               "stencil-test enable transition is invalid") ||
       !ExpectEqual(state.stencilFunc, 0x0205u, "stencil function") ||
       !ExpectEqual(state.stencilRef, 0x78u,
                    "masked stencil reference") ||
       !ExpectEqual(state.stencilFuncMask, 0x57u,
                    "masked stencil function mask") ||
       !ExpectEqual(state.stencilMask, 0x68u,
                    "masked stencil write mask") ||
       !ExpectEqual(state.stencilOpFail, 0x1E01u,
                    "stencil fail operation") ||
       !ExpectEqual(state.stencilOpZFail, 0x1E02u,
                    "stencil depth-fail operation") ||
       !ExpectEqual(state.stencilOpZPass, 0x1E03u,
                    "stencil depth-pass operation"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetAlphaRef | 0xE0000003u,
           0xABCDu) ||
       !ExpectEqual(state.alphaRef, 0xCDu,
                    "masked render-state method ID"))
    {
        return 1;
    }

    const std::uint32_t depthFuncBeforeUnknown = state.depthFunc;
    const std::uint32_t stencilMaskBeforeUnknown = state.stencilMask;
    if(cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, 0x00000400u, 0xFFFFFFFFu) ||
       !ExpectEqual(state.depthFunc, depthFuncBeforeUnknown,
                    "unknown method depth function") ||
       !ExpectEqual(state.stencilMask, stencilMaskBeforeUnknown,
                    "unknown method stencil mask"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetPolyOffsetPointEnable, 1) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetPolyOffsetLineEnable, 0) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetPolyOffsetFillEnable, 2) ||
       !Expect(state.polyOffsetPoint && !state.polyOffsetLine &&
                   state.polyOffsetFill,
               "polygon-offset enable transitions are invalid"))
    {
        return 1;
    }

    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetBlendColor, 0xAABBCCDDu) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetPolygonOffsetScaleFactor,
           0x3E4CCCCDu) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetPolygonOffsetBias,
           0xBE4CCCCDu) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetZMinMaxControl, 0x00000120u) ||
       !cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, PgraphRenderStateMethod::SetColorClearValue, 0x11223344u) ||
       !ExpectEqual(state.blendColor, 0xAABBCCDDu, "blend color") ||
       !ExpectEqual(state.polygonOffsetScaleFactor, 0x3E4CCCCDu,
                    "polygon offset scale factor bits") ||
       !ExpectEqual(state.polygonOffsetBias, 0xBE4CCCCDu,
                    "polygon offset bias bits") ||
       !ExpectEqual(state.zMinMaxControl, 0x00000120u, "zmin/zmax control") ||
       !ExpectEqual(state.colorClearValue, 0x11223344u, "color clear value"))
    {
        return 1;
    }

    // Linear planar fog with a bias of 2 and a scale of -1/4.
    using cxbx::nv2a::ApplyPgraphRenderStateMethod;
    using cxbx::nv2a::DistanceFogFactor;
    if(!ApplyPgraphRenderStateMethod(state, 0x029Cu, 0x2601u) ||
       !ApplyPgraphRenderStateMethod(state, 0x02A0u, 2u) ||
       !ApplyPgraphRenderStateMethod(state, 0x02A8u, 0xFF123456u) ||
       !ApplyPgraphRenderStateMethod(state, 0x09C0u, 0x40000000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x09C4u, 0xBE800000u) ||
       !ExpectEqual(state.fogColor, 0x563412u, "fog color") ||
       !Expect(DistanceFogFactor(state, 2.0f) == 1.0f, "disabled fog preserves the fragment") ||
       !ApplyPgraphRenderStateMethod(state, 0x02A4u, 1u) ||
       !Expect(DistanceFogFactor(state, -1.0f) == 1.0f, "near fog clamp") ||
       !Expect(DistanceFogFactor(state, 2.0f) == 0.5f, "linear fog") ||
       !Expect(DistanceFogFactor(state, 8.0f) == 0.0f, "far fog clamp") ||
       !ApplyPgraphRenderStateMethod(state, 0x02A0u, 1u) ||
       !Expect(DistanceFogFactor(state, 1.0f) == 0.75f, "radial linear fog") ||
       !ApplyPgraphRenderStateMethod(state, 0x02A4u, 0u) ||
       !Expect(DistanceFogFactor(state, 8.0f) == 1.0f, "disabling fog ignores stale parameters"))
    {
        return 1;
    }

    auto exponential = state;
    exponential.fogEnable = true;
    exponential.fogGenMode = 2;
    exponential.fogBias = 1.5f;
    exponential.fogScale = -0.0625f;
    exponential.fogMode = 0x0800u;
    if(!Expect(DistanceFogFactor(exponential, 1.0f) == 0.5f, "exponential distance fog") ||
       !Expect(DistanceFogFactor(exponential, -1.0f) == 1.0f, "exponential near clamp"))
        return 1;
    exponential.fogMode = 0x0801u;
    if(!Expect(DistanceFogFactor(exponential, 4.0f) == 0.25f, "squared exponential distance fog") ||
       !Expect(DistanceFogFactor(exponential, -4.0f) == 0.25f, "squared fog symmetry") ||
       !Expect(DistanceFogFactor(exponential, 0.0f) == 1.0f, "clear foreground"))
        return 1;

    // Directional light 1 along +Y. The inverse model-view maps X to Y.
    const auto& lighting = state.lighting;
    if(!ApplyPgraphRenderStateMethod(state, 0x0314, 1) ||
       !ApplyPgraphRenderStateMethod(state, 0x0298, 0x14) ||
       !ApplyPgraphRenderStateMethod(state, 0x03BC, 4) ||
       !ApplyPgraphRenderStateMethod(state, 0x03A4, 1) ||
       !ApplyPgraphRenderStateMethod(state, 0x0590, 0x40000000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x10B8, 0x40800000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x108C, 0x3F000000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x1084, 0x3E800000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x0A18, 0x3E800000u) ||
       !ApplyPgraphRenderStateMethod(state, 0x03B0, 0x3F000000u) ||
       !Expect(lighting.UsesDirectionalLights(), "directional vertex material") ||
       !ExpectEqual(lighting.Shade({ 1, 0, 0, 0 }, 0x7F808040u), 0x7F402060u, "lit vertex") ||
       !ExpectEqual(lighting.Shade({ -1, 0, 0, 0 }, 0x7F808040u), 0x7F002060u, "back-facing vertex") ||
       !ApplyPgraphRenderStateMethod(state, 0x03BC, 6) ||
       !Expect(!lighting.UsesDirectionalLights(), "mixed local and directional lights") ||
       !ApplyPgraphRenderStateMethod(state, 0x03BC, 4) ||
       !ApplyPgraphRenderStateMethod(state, 0x0314, 0) ||
       !Expect(!lighting.UsesDirectionalLights(), "disabled lighting"))
    {
        return 1;
    }

    // The D3D8 deferred-state ring passes the encoded PGRAPH register form
    // (0x0004xxxx); the decoder must mask down to the method index.
    if(!cxbx::nv2a::ApplyPgraphRenderStateMethod(
           state, 0x0004034Cu, 0x55667788u) ||
       !ExpectEqual(state.blendColor, 0x55667788u,
                    "encoded register-form blend color"))
    {
        return 1;
    }

    return 0;
}
