// SPDX-License-Identifier: MIT
#include "hw/nv2a_software.h"
#include "core/nv2a_raster.h"
#include "core/nv2a_texel.h"
#include "core/vertex_shader_translator.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace cxbx::nv2a
{
namespace
{
using Word = std::uint32_t;
using Bytes = SoftwareRenderer::Bytes;
Word Load(const std::uint8_t* src, Word size = 4)
{
    Word value = 0;
    std::memcpy(&value, src, size);
    return value;
}

void Store(std::uint8_t* dest, Word value, Word size = 4)
{
    std::memcpy(dest, &value, size);
}

Word ColorMask(Word rgba)
{
    return ((rgba & 1u) ? 0xff0000u : 0u) | ((rgba & 2u) ? 0xff00u : 0u) | ((rgba & 4u) ? 0xffu : 0u) | ((rgba & 8u) ? 0xff000000u : 0u);
}

struct Plane
{
    Bytes bytes;
    Word pitch{}, bpp{};
    Word Width() const { return pitch / bpp; }
    Word Height() const { return pitch ? static_cast<Word>(bytes.size() / pitch) : 0; }
    std::uint8_t* Pixel(Word x, Word y) const { return bytes.data() + y * pitch + x * bpp; }
};

Word Interpolate(Word a, Word b, float t)
{
    Word color = 0;
    for(unsigned shift = 0; shift < 32; shift += 8)
    {
        const auto x = static_cast<float>((a >> shift) & 255u);
        const auto y = static_cast<float>((b >> shift) & 255u);
        color |= static_cast<Word>(x + (y - x) * t + 0.5f) << shift;
    }
    return color;
}

// General combiners read the same color registers as the final combiner.
// Compute RGB and alpha from the preceding stage before publishing either.
Word Combine(const PgraphCombinerState& state, Word diffuse, const std::array<Word, 4>& samples)
{
    FinalCombinerRegisters regs{};
    regs.primary = diffuse;
    regs.texture0 = samples[0];
    regs.texture1 = samples[1];
    regs.texture2 = samples[2];
    regs.texture3 = samples[3];
    regs.r0 = samples[0] & 0xff000000u;
    const auto count = std::min(state.control & 15u, PgraphCombinerStageCount);
    for(Word i = 0; i < count; ++i)
    {
        const auto& stage = state.stages[i];
        regs.constant0 = state.stages[(state.control & 0x1000u) ? i : 0].factor0;
        regs.constant1 = state.stages[(state.control & 0x10000u) ? i : 0].factor1;
        Word next = 0;
        for(int component = 0; component < 4; ++component)
        {
            const Word icw = component == 3 ? stage.alphaIcw : stage.colorIcw;
            const Word ocw = component == 3 ? stage.alphaOcw : stage.colorOcw;
            const auto input = [&](unsigned shift)
            {
                constexpr int unused[3]{};
                return detail::FinalCombinerInput((icw >> shift) & 255u, component, regs, unused, unused);
            };
            const auto product = [](int a, int b)
            { return (a * b + (a * b < 0 ? -127 : 127)) / 255; };
            const auto value = SelectRegisterCombinerOutput(product(input(24), input(16)), product(input(8), input(0)), ocw,
                                                            detail::PackedChannel(regs.r0, component));
            next |= Word(value) << (component == 3 ? 24 : 16 - component * 8);
        }
        regs.r0 = next;
    }
    if(!IsPgraphFinalCombinerComplete(state) || IsFinalCombinerPassthroughR0(state.finalCombinerCw0, state.finalCombinerCw1))
    {
        return regs.r0;
    }
    regs.constant0 = state.finalFactor0;
    regs.constant1 = state.finalFactor1;
    return RunFinalCombiner(state.finalCombinerCw0, state.finalCombinerCw1, regs);
}

struct Texture
{
    Bytes bytes;
    TexelLayout layout{};
    Word width{}, height{}, pitch{}, address{}, control{};
    bool linear{};

    Word Read(int x, int y) const
    {
        const auto wrap = [](int coord, int extent, Word mode) -> Word
        {
            if(mode == 1)
            {
                return (coord % extent + extent) % extent;
            }
            if(mode == 2)
            {
                const auto t = (coord % (2 * extent) + 2 * extent) % (2 * extent);
                return std::min(t, 2 * extent - 1 - t);
            }
            return std::clamp(coord, 0, extent - 1);
        };
        const auto u = wrap(x, static_cast<int>(width), address & 15u);
        const auto v = wrap(y, static_cast<int>(height), (address >> 8u) & 15u);
        Word offset = v * pitch + u * layout.bytes;
        if(layout.swizzled)
        {
            Word index = 0, bit = 1;
            for(Word mask = 1; mask < width || mask < height; mask <<= 1u)
            {
                if(mask < width)
                {
                    if(u & mask)
                    {
                        index |= bit;
                    }
                    bit <<= 1u;
                }
                if(mask < height)
                {
                    if(v & mask)
                    {
                        index |= bit;
                    }
                    bit <<= 1u;
                }
            }
            offset = index * layout.bytes;
        }
        return UnpackTexel(Load(bytes.data() + offset, layout.bytes), layout.kind);
    }

    Word Sample(float u, float v) const
    {
        if(!std::isfinite(u) || !std::isfinite(v) || std::abs(u) > 65536 || std::abs(v) > 65536)
        {
            return 0;
        }
        const float x = u * width - (linear ? 0.5f : 0.0f), y = v * height - (linear ? 0.5f : 0.0f);
        const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
        if(!linear)
        {
            return Read(i, j);
        }
        return Interpolate(Interpolate(Read(i, j), Read(i + 1, j), x - i), Interpolate(Read(i, j + 1), Read(i + 1, j + 1), x - i), y - j);
    }
};
} // namespace

struct SoftwareRenderer::Target
{
    Plane color, depth;
    std::array<Texture, 4> samplers{};
    Word mask{};
};

struct SoftwareRenderer::Vertex
{
    float x{}, y{}, z{}, rhw{};
    Word color{};
    std::array<PgraphVertexComponents, 4> uv{};
};

SoftwareRenderer::SoftwareRenderer(Map resolve) : map(std::move(resolve))
{
}

SoftwareRenderer::Target SoftwareRenderer::Bind() const
{
    Target target{};
    target.color = { map(surface.contextDmaColor, surface.colorOffset), surface.colorPitch, 4 };
    target.depth = { map(surface.contextDmaZeta, surface.zetaOffset), surface.zetaPitch, surface.zetaFormat == 2 ? 4u : 2u };
    target.mask = ColorMask(render.colorWriteMask);
    for(unsigned i = 0; i < textures.stages.size(); ++i)
    {
        const auto& stage = textures.stages[i];
        if(!(stage.control0 & 0x40000000u))
        {
            continue;
        }
        const auto layout = DecodeTexelLayout((stage.format >> 8u) & 255u);
        const Word width = layout.swizzled ? 1u << ((stage.format >> 20u) & 15u) : stage.imageRect >> 16u;
        const Word height = layout.swizzled ? 1u << ((stage.format >> 24u) & 15u) : stage.imageRect & 65535u;
        const Word pitch = layout.swizzled || !(stage.control1 >> 16u) ? width * layout.bytes : stage.control1 >> 16u;
        const auto bytes = map(SelectPgraphTextureDmaHandle(textures, stage.format), stage.offset);
        if(!width || !height || width > 4096 || height > 4096 || !layout.bytes || layout.kind == 5 || pitch < width * layout.bytes ||
           std::uint64_t(pitch) * height > bytes.size())
        {
            continue;
        }
        target.samplers[i] = { bytes, layout, width, height, pitch, stage.address, stage.control0, ((stage.filter >> 24u) & 15u) == 2 };
    }
    return target;
}

void SoftwareRenderer::Clear(Word flags)
{
    const auto target = Bind();
    const auto fill = [&](const Plane& plane, Word value, Word mask)
    {
        if(!mask)
        {
            return;
        }
        const auto right = std::min(plane.Width(), (surface.clearRectHorizontal >> 16u) + 1);
        const auto bottom = std::min(plane.Height(), (surface.clearRectVertical >> 16u) + 1);
        for(Word y = surface.clearRectVertical & 65535u; y < bottom; ++y)
        {
            for(Word x = surface.clearRectHorizontal & 65535u; x < right; ++x)
            {
                auto* pixel = plane.Pixel(x, y);
                Store(pixel, (Load(pixel, plane.bpp) & ~mask) | (value & mask), plane.bpp);
            }
        }
    };
    // CLEAR_SURFACE has its own write enables, independent of fragment masks.
    fill(target.color, surface.colorClearValue, ColorMask(flags >> 4u));
    const Word zMask = target.depth.bpp == 4 ? 0xffffff00u : 0xffffu;
    fill(target.depth, surface.zStencilClearValue, ((flags & 1u) ? zMask : 0u) | ((flags & 2u) && target.depth.bpp == 4 ? 255u : 0u));
}

bool SoftwareRenderer::Fetch(Vertex& result, const PgraphVertexFetchPlan& plan, Word index, std::span<const std::uint8_t> inlined) const
{
    PgraphVertexAttributeValues values{};
    Word supplied = 0;
    for(Word i = 0; i < plan.attributes.size(); ++i)
    {
        const auto& attribute = plan.attributes[i];
        if(!attribute.componentCount || attribute.source == PgraphVertexFetchSource::Disabled)
        {
            continue;
        }
        const auto request = BuildPgraphVertexAttributeFetchRequest(attribute, index, PgraphVertexAttributeReadPurpose::VertexProgram);
        PgraphVertexAttributeBytes bytes{};
        if(!request.fetchOffset.valid)
        {
            return false;
        }
        if(attribute.source == PgraphVertexFetchSource::Inline)
        {
            if(!ReadInlineVertexAttribute(inlined, request, bytes))
            {
                return false;
            }
        }
        else
        {
            const auto buffer = map(plan.contextDmaVertex, request.fetchOffset.relativeByteOffset);
            const auto count = request.accessPlan.byteSpan.captureByteCount;
            if(buffer.size() < count || count > bytes.size())
            {
                return false;
            }
            std::memcpy(bytes.data(), buffer.data(), count);
        }
        values[i] = DecodePgraphVertexAttribute(attribute, bytes);
        supplied |= 1u << i;
    }
    if(!(supplied & 1u))
    {
        return false;
    }
    const auto fixed = BuildPgraphFixedFunctionVertexInput(values, plan, supplied);
    result.color = fixed.diffuseColor;
    result.uv = fixed.textureCoordinates;
    if(transform.executionMode == 2 && transform.programInstructionCount)
    {
        using namespace XTL::VshDiagnostics;
        const auto program = std::span(transform.program).first(transform.programInstructionCount * 4);
        const auto input = BuildPgraphVertexProgramInput(values, supplied);
        const float* lanes[4]{ input.data(), input.data(), input.data(), input.data() };
        VertexShaderOutput outputs[4]{};
        if(!ExecuteRasterVertexGroup(program, transform.programStart, transform.constants.data(), lanes, outputs))
        {
            return false;
        }
        const auto& v = outputs[0];
        result.rhw = IsUsableHomogeneousW(v.position[3]) ? 1.0f / v.position[3] : 1.0f;
        // Snap to the NV2A subpixel grid before evaluating edge coverage.
        result.x = std::floor(v.position[0] * result.rhw * 16.0f) / 16.0f;
        result.y = std::floor(v.position[1] * result.rhw * 16.0f) / 16.0f;
        result.z = v.position[2] * result.rhw;
        if(RasterProgramWritesDiffuseRgb(program, transform.programStart))
        {
            const auto pack = [](float c) -> Word
            { return std::isfinite(c) ? static_cast<Word>(std::clamp(c, 0.0f, 1.0f) * 255 + 0.5f) : 0; };
            result.color = pack(v.colors[3]) << 24u | pack(v.colors[0]) << 16u | pack(v.colors[1]) << 8u | pack(v.colors[2]);
        }
        for(unsigned i = 0; i < 4; ++i)
        {
            std::copy_n(v.texCoords + 4 * i, 4, result.uv[i].begin());
        }
    }
    else
    {
        const auto transformed = TransformPgraphFixedFunctionPosition(transform, { fixed.position });
        result.x = transformed.screenPosition[0];
        result.y = transformed.screenPosition[1];
        result.z = transformed.screenPosition[2];
        result.rhw = transformed.inverseW;
    }
    for(auto& coords : result.uv)
    {
        const auto projected = ProjectTexture2D(coords[0], coords[1], coords[3], result.rhw);
        coords[0] = projected.u;
        coords[1] = projected.v;
        coords[3] = projected.interpolationWeight;
    }
    return std::abs(result.x) < 1e7f && std::abs(result.y) < 1e7f && std::isfinite(result.z) && std::isfinite(result.rhw);
}

void SoftwareRenderer::Draw(const PgraphDrawAction& action, const PgraphVertexFetchPlan& plan, std::span<const std::uint8_t> inlined)
{
    const auto target = Bind();
    if(!target.color.Height() || !surface.clipWidth || !surface.clipHeight)
    {
        return;
    }
    Vertex first{}, previous{}, current{}, next{};
    for(Word i = 0; i < action.vertexCount; ++i)
    {
        const auto index = action.kind == PgraphDrawActionKind::Indexed ? draws.elementIndices[i] : action.startVertex + i;
        if(!Fetch(next, plan, index, inlined))
        {
            return;
        }
        if(!i || (action.beginOp == 8 && i % 4 == 0))
        {
            first = next;
        }
        switch(action.beginOp)
        {
            case 5: // Triangle list
                if(i % 3 == 2)
                {
                    Triangle(target, previous, current, next);
                }
                break;
            case 6: // Triangle strip
                if(i >= 2)
                {
                    Triangle(target, i % 2 ? current : previous, i % 2 ? previous : current, next);
                }
                break;
            case 7:  // Triangle fan
            case 10: // Convex polygon
                if(i >= 2)
                {
                    Triangle(target, first, current, next);
                }
                break;
            case 8: // Quad list
                if(i % 4 >= 2)
                {
                    Triangle(target, first, current, next);
                }
                break;
            default: return;
        }
        previous = current;
        current = next;
    }
}

void SoftwareRenderer::Method(Word method, Word data)
{
    const auto result = ApplyPgraphSurfaceMethod(surface, method, data);
    if(result.kind == PgraphSurfaceStepKind::ClearSurface)
    {
        Clear(result.data);
        return;
    }
    if(result.kind != PgraphSurfaceStepKind::Unhandled || ApplyPgraphRenderStateMethod(render, method, data) ||
       ApplyPgraphVertexStateMethod(arrays, method, data) || ApplyPgraphTransformMethod(transform, method, data) ||
       ApplyPgraphTextureMethod(textures, method, data).kind != PgraphTextureStepKind::Unhandled ||
       ApplyPgraphCombinerStateMethod(combiner, method, data))
    {
        return;
    }
    // Immediate 4UB attributes arrive in register RGBA order. Convert them
    // to the D3DCOLOR packing used by the shared array decoder.
    if(method == PgraphVertexSubmissionMethod::SetVertexData4Ub + PgraphVertexDiffuseAttribute * 4)
    {
        data = AbgrToArgb(data);
    }
    const auto op = draws.beginOp;
    const auto step = ApplyPgraphDrawMethod(draws, method, data);
    if(step.action.kind != PgraphDrawActionKind::None)
    {
        Draw(step.action, BuildPgraphVertexFetchPlan(arrays));
    }
    if(step.kind == PgraphDrawStepKind::End)
    {
        const auto action = SnapshotPgraphVertexBatch(batch);
        PgraphVertexLayout layout{};
        const bool immediate = action.kind == PgraphVertexBatchKind::Immediate;
        if(immediate)
        {
            layout = BuildPgraphImmediateVertexLayout(arrays, batch.immediateFormats);
        }
        if(action.wordCount && !action.overflow && (immediate || BuildPgraphInlineVertexLayout(arrays, layout)) && layout.stride)
        {
            const auto& words = immediate ? batch.immediateWords : batch.inlineWords;
            const auto bytes = action.wordCount * 4;
            Draw({ PgraphDrawActionKind::Direct, op, 0, bytes / layout.stride }, BuildPgraphInlineVertexFetchPlan(layout),
                 { reinterpret_cast<const std::uint8_t*>(words.data()), bytes });
        }
        ResetPgraphVertexSubmissionBatch(batch);
    }
    else if(step.kind == PgraphDrawStepKind::Unhandled)
    {
        static_cast<void>(ApplyPgraphVertexSubmissionMethod(batch, method, data));
    }
}

void SoftwareRenderer::Triangle(const Target& target, const Vertex& a, const Vertex& b, const Vertex& c) const
{
    const auto edge = [](const Vertex& p, const Vertex& q, float x, float y)
    { return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x); };
    const float area = edge(a, b, c.x, c.y);
    if(std::abs(area) < 1e-8f)
    {
        return;
    }
    const bool front = (area > 0) == (render.frontFace == 0x900);
    if(render.cullEnable && (render.cullFace == 0x408 || render.cullFace == (front ? 0x404u : 0x405u)))
    {
        return;
    }
    // Canonicalize winding for the top-left coverage rule.
    const auto& v = area < 0 ? c : b;
    const auto& w = area < 0 ? b : c;
    const float inverse = 1.0f / std::abs(area);
    const auto covered = [](float e, const Vertex& p, const Vertex& q)
    { return e > 0 || (e == 0 && (q.y < p.y || (q.y == p.y && q.x > p.x))); };
    // A clamped linear image may receive texel-space UVs. Keep normalized
    // wrap and mirror coordinates intact for repeated images.
    std::array<bool, 4> texelSpace{};
    for(unsigned i = 0; i < texelSpace.size(); ++i)
    {
        const auto& tex = target.samplers[i];
        const auto fullExtent = [&](const Vertex& vertex)
        { return std::abs(vertex.uv[i][0]) >= tex.width || std::abs(vertex.uv[i][1]) >= tex.height; };
        texelSpace[i] = !tex.layout.swizzled && (tex.address & 0xf0fu) == 0x303 && tex.width > 1 && tex.height > 1 &&
                        (fullExtent(a) || fullExtent(b) || fullExtent(c));
    }
    const auto& color = target.color;
    const auto& depth = target.depth;
    int left = std::max(int(surface.clipX), int(std::floor(std::min({ a.x, b.x, c.x }))));
    int top = std::max(int(surface.clipY), int(std::floor(std::min({ a.y, b.y, c.y }))));
    int right = std::min({ int(surface.clipX + surface.clipWidth), int(color.Width()), int(std::ceil(std::max({ a.x, b.x, c.x }))) });
    int bottom = std::min({ int(surface.clipY + surface.clipHeight), int(color.Height()), int(std::ceil(std::max({ a.y, b.y, c.y }))) });
    render.windowClip.Intersect(left, top, right, bottom);
    for(int y = top; y < bottom; ++y)
    {
        for(int x = left; x < right; ++x)
        {
            const float px = x + 0.5f, py = y + 0.5f;
            const float e0 = edge(v, w, px, py), e1 = edge(w, a, px, py), e2 = edge(a, v, px, py);
            if(!covered(e0, v, w) || !covered(e1, w, a) || !covered(e2, a, v))
            {
                continue;
            }
            const float u0 = e0 * inverse, u1 = e1 * inverse, u2 = e2 * inverse;
            Word src = a.color;
            if(a.color != v.color || a.color != w.color)
            {
                src = 0;
                for(unsigned shift = 0; shift < 32; shift += 8)
                {
                    const float component = u0 * static_cast<float>((a.color >> shift) & 255u) + u1 * static_cast<float>((v.color >> shift) & 255u) + u2 * static_cast<float>((w.color >> shift) & 255u);
                    src |= std::min(255u, static_cast<Word>(component + 0.5f)) << shift;
                }
            }
            std::array<Word, 4> samples{};
            bool killed = false;
            for(unsigned stage = 0; stage < target.samplers.size(); ++stage)
            {
                const auto& tex = target.samplers[stage];
                if(tex.bytes.empty())
                {
                    continue;
                }
                const float f0 = u0 * a.uv[stage][3], f1 = u1 * v.uv[stage][3], f2 = u2 * w.uv[stage][3];
                const float weight = f0 + f1 + f2;
                if(!IsUsableHomogeneousW(weight))
                {
                    continue;
                }
                const auto coordinate = [&](unsigned i)
                { return (f0 * a.uv[stage][i] + f1 * v.uv[stage][i] + f2 * w.uv[stage][i]) / weight; };
                auto u = coordinate(0), t = coordinate(1);
                if(texelSpace[stage])
                {
                    u = NormalizeLinearTextureCoordinate(u, tex.width);
                    t = NormalizeLinearTextureCoordinate(t, tex.height);
                }
                const auto sample = tex.Sample(u, t);
                if(TextureAlphaKill(tex.control, sample))
                {
                    killed = true;
                    break;
                }
                samples[stage] = sample;
                if(!(combiner.control & 15u))
                {
                    src = ModulateArgb(src, sample);
                }
            }
            if(combiner.control & 15u)
            {
                src = Combine(combiner, src, samples);
            }
            if(killed || (render.alphaTest && !CompareFragment(render.alphaFunc, src >> 24u, render.alphaRef & 255u)))
            {
                continue;
            }
            if((render.depthTest || render.stencilTest) && Word(x) < depth.Width() && Word(y) < depth.Height())
            {
                auto* pixel = depth.Pixel(x, y);
                const auto old = Load(pixel, depth.bpp);
                const bool packed = depth.bpp == 4;
                const Word stencil = old & 255u;
                const Word mask = render.stencilFuncMask & 255u;
                const bool stencilPass =
                    !packed || !render.stencilTest || CompareFragment(render.stencilFunc, render.stencilRef & mask, stencil & mask);
                const float z = u0 * a.z + u1 * v.z + u2 * w.z;
                if(!std::isfinite(z))
                {
                    continue;
                }
                const float maximum = packed ? 16777215.0f : 65535.0f;
                const float scaled = transform.executionMode == 2 ? z : z * maximum;
                const auto zValue = static_cast<Word>(std::clamp(scaled, 0.0f, maximum));
                const bool depthPass = !render.depthTest || CompareFragment(render.depthFunc, zValue, packed ? old >> 8u : old);
                auto value = old;
                if(packed && render.stencilTest)
                {
                    const Word op = !stencilPass ? render.stencilOpFail : depthPass ? render.stencilOpZPass
                                                                                    : render.stencilOpZFail;
                    const Word writeMask = render.stencilMask & 255u;
                    value = (old & ~writeMask) | (ApplyStencilOp(op, stencil, render.stencilRef) & writeMask);
                }
                if(stencilPass && depthPass && render.depthTest && render.depthWrite)
                {
                    value = packed ? (zValue << 8u) | (value & 255u) : zValue;
                }
                Store(pixel, value, depth.bpp);
                if(!stencilPass || !depthPass)
                {
                    continue;
                }
            }
            auto* out = color.Pixel(x, y);
            const auto dst = Load(out);
            if(render.blendEnable)
            {
                src = BlendPixel(src, dst, render.blendSourceFactor, render.blendDestinationFactor, render.blendEquation, render.blendColor);
            }
            Store(out, (src & target.mask) | (dst & ~target.mask));
        }
    }
}
} // namespace cxbx::nv2a
