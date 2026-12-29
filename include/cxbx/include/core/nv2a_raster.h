#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace cxbx::nv2a
{
// Three register-combiner stages copy T0, add T1, then scale alpha by C0.
constexpr std::uint32_t CombineAddTextures(std::uint32_t first, std::uint32_t second,
                                           std::uint32_t factor) noexcept
{
    const auto alpha = (first >> 24) * (second >> 24) * (factor >> 24);
    auto color = ((alpha + 32512u) / 65025u) << 24;
    for(unsigned shift = 0; shift < 24; shift += 8)
    {
        const auto sum = ((first >> shift) & 255u) + ((second >> shift) & 255u);
        color |= (sum > 255u ? 255u : sum) << shift;
    }
    return color;
}

// The low bit of each standard MIN mode selects point versus linear
// within a mip level. Preserve the existing fallback for special modes.
constexpr unsigned MinFilter(std::uint32_t filter, unsigned mag) noexcept
{
    const auto mode = (filter >> 16) & 15u;
    return mode >= 1 && mode <= 6 ? 2u - (mode & 1u) : mag;
}

// Kelvin MIN modes 3/4 select a single mip and 5/6 blend two levels.
// The bias is signed 5.8, while both CONTROL0 limits are unsigned 4.8.
struct MipSampling
{
    unsigned filter;
    float bias;
    unsigned minLod;
    unsigned maxLod;
};

constexpr MipSampling DecodeMipSampling(std::uint32_t filter, std::uint32_t control0) noexcept
{
    const auto mode = (filter >> 16) & 15u;
    const auto mip = mode >= 3 && mode <= 6 ? (mode - 1) / 2 : 0u;
    const int bias = static_cast<int>((filter & 0x1FFFu) ^ 0x1000u) - 0x1000;
    return { mip, bias / 256.0f, (control0 >> 18) & 0xFFFu, (control0 >> 6) & 0xFFFu };
}

// Preserve submission order while transforming each referenced vertex once.
// Tag the high half of each slot with the draw generation to avoid clearing
// the whole table or following a second pointer for every element.
struct CompactIndices
{
    std::vector<std::uint32_t> vertices;
    std::vector<std::uint16_t> elements;

    bool Build(std::span<const std::uint32_t> indices)
    {
        vertices.clear();
        elements.clear();
        if(indices.size() > slots.size())
        {
            return false;
        }
        generation += 0x10000u;
        if(!generation)
        {
            slots.fill(0);
            generation = 0x10000u;
        }
        elements.resize(indices.size());
        vertices.reserve(indices.size());
        size_t next = 0;
        for(auto index : indices)
        {
            if(index >= slots.size())
            {
                return false;
            }
            auto& slot = slots[index];
            if(slot < generation)
            {
                slot = generation | static_cast<std::uint32_t>(vertices.size());
                vertices.push_back(index);
            }
            elements[next++] = static_cast<std::uint16_t>(slot);
        }
        return vertices.size() >= 3 && vertices.size() < indices.size();
    }

  private:
    std::uint32_t generation{};
    std::array<std::uint32_t, 65536> slots{};
};

constexpr std::uint16_t PackRgb565(std::uint32_t argb)
{
    return static_cast<std::uint16_t>(((argb >> 8) & 0xF800u) |
                                      ((argb >> 5) & 0x07E0u) |
                                      ((argb >> 3) & 0x001Fu));
}

// A clip rectangle describes a pass, not the size of its backing image.
// Only infer full scanout height for whole, aligned buffers in a flip chain.
constexpr bool IsScanoutBuffer(std::uint32_t allocationBytes, std::uint32_t offset,
                               std::uint32_t pitch, std::uint32_t height)
{
    const auto bytes = static_cast<std::uint64_t>(pitch) * height;
    return bytes && offset < allocationBytes && allocationBytes % bytes == 0 && offset % bytes == 0;
}

// One cache per transform range. Entries always refer to the first occurrence
// of an index, so copies never depend on other copies in the same group.
class RasterVertexCache
{
  public:
    bool reuse(std::span<const std::uint32_t> indices, std::uint32_t to,
               std::uint32_t firstPending, auto copy, auto&& flush)
    {
        const auto index = indices[to];
        auto& slot = previous[index % previous.size()];
        if(!slot || indices[slot - 1] != index)
        {
            slot = to + 1;
            return false;
        }

        const auto from = slot - 1;
        if(from < firstPending)
        {
            copy(to, from);
        }
        else if(count < deferred.size())
        {
            // A colliding index may evict this entry before the group runs.
            deferred[count++] = { to, from };
        }
        else
        {
            // Degenerate strips can repeat a single index indefinitely.
            flush();
            copy(to, from);
        }
        return true;
    }

    void commit(auto copy)
    {
        for(std::size_t i = 0; i < count; ++i)
        {
            copy(deferred[i].to, deferred[i].from);
        }
        count = 0;
    }

  private:
    struct Copy
    {
        std::uint32_t to;
        std::uint32_t from;
    };
    std::array<std::uint32_t, 64> previous{};
    std::array<Copy, 16> deferred{};
    std::size_t count = 0;
};

inline constexpr std::uint32_t TextureControl0AlphaKillEnable = 1u << 2;

// Texture alpha kill discards the fragment before the combiner, even
// when the independent alpha test on the final color is disabled.
inline constexpr bool TextureAlphaKill(std::uint32_t control0, std::uint32_t texel) noexcept
{
    return (control0 & TextureControl0AlphaKillEnable) != 0 && (texel >> 24) == 0;
}

inline constexpr std::uint32_t AbgrToArgb(std::uint32_t color) noexcept
{
    return (color & 0xFF00FF00u) | ((color & 0xFFu) << 16) | ((color >> 16) & 0xFFu);
}

// Half-open clip rows owned by one participant in a parallel draw. Each
// participant processes the entire primitive list in submission order.
struct RasterRows
{
    int first;
    int end;
};

// A sample from another worker's output makes the draw order observable.
// Compare differences so an interval ending at the address limit is valid.
inline constexpr bool RasterSpansOverlap(std::uintptr_t a, std::size_t aSize,
                                         std::uintptr_t b, std::size_t bSize) noexcept
{
    return aSize != 0 && bSize != 0 && (a <= b ? b - a < aSize : a - b < bSize);
}

inline constexpr RasterRows PartitionRasterRows(
    int top, int bottom, unsigned slot, unsigned participants) noexcept
{
    if(bottom <= top || slot >= participants)
    {
        return { top, top };
    }
    const auto height = static_cast<std::int64_t>(bottom) - top;
    return { static_cast<int>(top + height * slot / participants),
             static_cast<int>(top + height * (slot + 1) / participants) };
}

inline constexpr bool IsUsableHomogeneousW(float w) noexcept
{
    return w > 1.0e-5f && w < (std::numeric_limits<float>::max)();
}

inline constexpr bool CanRasterizeHomogeneousTriangle(
    float w0, float w1, float w2) noexcept
{
    return IsUsableHomogeneousW(w0) && IsUsableHomogeneousW(w1) &&
           IsUsableHomogeneousW(w2);
}

// A vertex program emits oPos already in screen space, so w only drives
// perspective-correct attribute interpolation -- it is not a divisor. A 2D
// pass-through program may therefore never write oPos.w, leaving it at zero,
// which CanRasterizeHomogeneousTriangle would reject and so drop the whole
// primitive. Map that degenerate case onto a neutral w. A negative w still
// means behind the viewer and must keep failing the guard, so it is preserved.
inline constexpr float NeutralizeDegenerateScreenSpaceW(float w) noexcept
{
    return (w > -1.0e-5f && w < 1.0e-5f) ? 1.0f : w;
}

struct ProjectedTextureCoordinates
{
    float u;
    float v;
    float interpolationWeight;
};

struct LinearDisplayFilterPass
{
    bool immediate = false;
    std::uint32_t primitive = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t sourceOffset = 0;
    std::uint32_t sourceFormat = 0;
    std::uint32_t sourceControl0 = 0;
    std::uint32_t sourceControl1 = 0;
    std::uint32_t sourceImageRect = 0;
    std::uint32_t destinationOffset = 0;
    std::uint32_t destinationPitch = 0;
    std::uint32_t destinationWidth = 0;
    std::uint32_t destinationHeight = 0;
    std::uint32_t shaderStageProgram = 0;
    std::uint32_t combinerControl = 0;
    bool depthTest = false;
    bool blend = false;
    bool alphaTest = false;
    bool stencilTest = false;
    float x[3] = {};
    float y[3] = {};
    float u[3] = {};
    float v[3] = {};
};

struct LinearDisplayFilterPlan
{
    bool valid = false;
    float sourceWidth = 0.0f;
    float sourceHeight = 0.0f;
};

struct PalettedTextPass
{
    bool inlineVertices = false;
    std::uint32_t primitive = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t textureOffset = 0;
    std::uint32_t textureFormat = 0;
    std::uint32_t textureControl0 = 0;
    std::uint32_t texturePalette = 0;
    std::uint32_t shaderStageProgram = 0;
    std::uint32_t combinerControl = 0;
    bool blend = false;
    std::uint32_t blendSourceFactor = 0;
    std::uint32_t blendDestinationFactor = 0;
    std::uint32_t blendEquation = 0;
    bool alphaTest = false;
    bool depthTest = false;
    bool stencilTest = false;
    bool normalizedCoordinates = false;
    float minU = 0.0f;
    float maxU = 0.0f;
    float minV = 0.0f;
    float maxV = 0.0f;
};

// Some XDK text batches rely on pixel state restored from a GPU context rather
// than resubmitting it in the method stream. Restrict reconstruction to
// normalized P8 font-atlas quads with the complete observed render-state shape.
inline constexpr bool IsLegacyPalettedTextState(
    const PalettedTextPass& pass) noexcept
{
    constexpr std::uint32_t Quads = 8u;
    constexpr std::uint32_t TextureEnable = 0x40000000u;
    constexpr std::uint32_t Texture2D = 2u;
    constexpr std::uint32_t Paletted8 = 0x0Bu;
    constexpr std::uint32_t SourceAlpha = 0x0302u;
    constexpr std::uint32_t OneMinusSourceAlpha = 0x0303u;
    constexpr std::uint32_t Add = 0x8006u;

    const std::uint32_t dimension = (pass.textureFormat >> 4) & 0xFu;
    const std::uint32_t colorFormat = (pass.textureFormat >> 8) & 0xFFu;
    const std::uint32_t sizeU = (pass.textureFormat >> 20) & 0xFu;
    const std::uint32_t sizeV = (pass.textureFormat >> 24) & 0xFu;
    if(!pass.inlineVertices || pass.primitive != Quads ||
       pass.vertexCount < 4u || (pass.vertexCount % 4u) != 0u ||
       pass.textureOffset == 0u || pass.texturePalette == 0u ||
       dimension != Texture2D || colorFormat != Paletted8 ||
       sizeU == 0u || sizeU > 12u || sizeV == 0u || sizeV > 12u ||
       (pass.textureControl0 & TextureEnable) != 0u ||
       pass.shaderStageProgram != 0u ||
       (pass.combinerControl & 0xFFu) != 0u ||
       !pass.blend || pass.blendSourceFactor != SourceAlpha ||
       pass.blendDestinationFactor != OneMinusSourceAlpha ||
       pass.blendEquation != Add || !pass.alphaTest || !pass.depthTest ||
       pass.stencilTest)
    {
        return false;
    }

    return true;
}

inline constexpr bool IsLegacyPalettedTextPass(
    const PalettedTextPass& pass) noexcept
{
    if(!IsLegacyPalettedTextState(pass) || !pass.normalizedCoordinates)
    {
        return false;
    }

    constexpr float CoordinateEpsilon = 1.0e-4f;
    constexpr float MinimumSpan = 1.0e-6f;
    return pass.minU >= -CoordinateEpsilon &&
           pass.maxU <= 1.0f + CoordinateEpsilon &&
           pass.minV >= -CoordinateEpsilon &&
           pass.maxV <= 1.0f + CoordinateEpsilon &&
           pass.maxU - pass.minU > MinimumSpan &&
           pass.maxV - pass.minV > MinimumSpan;
}

// XDK software display filtering is submitted as a disabled linear-texture
// descriptor plus an oversized immediate triangle. The texture/combiner state
// normally restored from the GPU context is absent from a raw method replay, so
// recognize the complete geometry and state signature before reconstructing it.
inline constexpr LinearDisplayFilterPlan BuildLinearDisplayFilterPlan(
    const LinearDisplayFilterPass& pass) noexcept
{
    constexpr std::uint32_t TextureEnable = 0x40000000u;
    constexpr std::uint32_t LinearA8R8G8B8 = 0x12u;
    const std::uint32_t sourceColor = (pass.sourceFormat >> 8) & 0xFFu;
    const std::uint32_t sourcePitch = pass.sourceControl1 >> 16;
    const std::uint32_t sourceWidth = pass.sourceImageRect >> 16;
    const std::uint32_t sourceHeight = pass.sourceImageRect & 0xFFFFu;
    if(!pass.immediate || pass.primitive != 5u || pass.vertexCount != 3u ||
       pass.sourceOffset == 0u ||
       pass.sourceOffset == pass.destinationOffset ||
       sourceColor != LinearA8R8G8B8 ||
       (pass.sourceControl0 & TextureEnable) != 0u ||
       sourcePitch != pass.destinationPitch ||
       sourceWidth != pass.destinationWidth ||
       sourceHeight <= pass.destinationHeight ||
       pass.destinationWidth == 0u || pass.destinationHeight == 0u ||
       pass.shaderStageProgram != 0u ||
       (pass.combinerControl & 0xFFu) != 0u ||
       pass.depthTest || pass.blend || pass.alphaTest || pass.stencilTest)
    {
        return {};
    }

    constexpr float Epsilon = 1.0e-3f;
    const auto nearZero = [](float value)
    {
        return value > -Epsilon && value < Epsilon;
    };
    if(!nearZero(pass.x[0]) || !nearZero(pass.y[0]) ||
       !nearZero(pass.y[1]) || !nearZero(pass.x[2]) ||
       !nearZero(pass.u[0]) || !nearZero(pass.v[0]) ||
       !nearZero(pass.v[1]) || !nearZero(pass.u[2]) ||
       pass.x[1] < static_cast<float>(pass.destinationWidth) * 2.0f ||
       pass.y[2] < static_cast<float>(pass.destinationHeight) * 2.0f ||
       pass.u[1] <= 0.0f || pass.v[2] <= 0.0f)
    {
        return {};
    }

    const float usedSourceWidth =
        pass.u[1] * static_cast<float>(pass.destinationWidth) / pass.x[1];
    const float usedSourceHeight =
        pass.v[2] * static_cast<float>(pass.destinationHeight) / pass.y[2];
    if(usedSourceWidth < static_cast<float>(pass.destinationWidth) - 1.0f ||
       usedSourceWidth > static_cast<float>(sourceWidth) + 1.0f ||
       usedSourceHeight < static_cast<float>(pass.destinationHeight) ||
       usedSourceHeight > static_cast<float>(sourceHeight) + 1.0f)
    {
        return {};
    }

    return { true, usedSourceWidth, usedSourceHeight };
}

inline constexpr float NormalizeLinearTextureCoordinate(
    float coordinate, std::uint32_t dimension) noexcept
{
    return dimension != 0u ? coordinate / static_cast<float>(dimension) : 0.0f;
}

inline constexpr ProjectedTextureCoordinates ProjectTexture2D(
    float s, float t, float q, float inverseW) noexcept
{
    if(q > -1.0e-6f && q < 1.0e-6f)
    {
        return { s, t, inverseW };
    }

    return { s / q, t / q, q * inverseW };
}

inline constexpr bool IsFinalCombinerPassthroughR0(
    std::uint32_t inputsAbcd, std::uint32_t inputsEfg) noexcept
{
    return inputsAbcd == 0x0000000Cu &&
           ((inputsEfg >> 8) & 0xFFu) == 0x1Cu;
}

inline constexpr std::uint32_t ModulateArgb(std::uint32_t diffuse, std::uint32_t texel) noexcept
{
    if(diffuse == 0xFFFFFFFFu)
    {
        return texel;
    }
    std::uint32_t result = 0;
    for(unsigned shift = 0; shift < 32; shift += 8)
    {
        const auto channel = ((diffuse >> shift) & 255u) * ((texel >> shift) & 255u);
        result |= (channel / 255u) << shift;
    }
    return result;
}

// Apply the output scale after the register combiner's integer products.
// Saturate each component separately, including the alpha channel.
inline constexpr std::uint32_t ScaleArgb2(std::uint32_t color) noexcept
{
    const auto highBits = color & 0x80808080u;
    return ((color & 0x7F7F7F7Fu) << 1) | ((highBits >> 7) * 255u);
}

// Add two packed unsigned colors, saturating without carrying into
// adjacent channels.
inline constexpr std::uint32_t AddArgb(std::uint32_t a, std::uint32_t b) noexcept
{
    const auto sum = (a & 0x7F7F7F7Fu) + (b & 0x7F7F7F7Fu);
    const auto carry = ((a & b) | ((a | b) & sum)) & 0x80808080u;
    return (sum ^ ((a ^ b) & 0x80808080u)) | ((carry >> 7) * 255u);
}

// Two stages. R0 receives secondary + T1*T2 and doubled T0.a*primary.a.
// The next stage uses that alpha to weight the first result.
inline constexpr std::uint32_t CombineSpecularModulate(
    std::uint32_t primary, std::uint32_t secondary, std::uint32_t t0,
    std::uint32_t t1, std::uint32_t t2) noexcept
{
    const auto diffuse = ModulateArgb(t0, primary);
    const auto alpha = ScaleArgb2(diffuse) >> 24;
    const auto specular = AddArgb(secondary, ModulateArgb(t1, t2));
    const auto weighted = ModulateArgb(specular, alpha * 0x01010101u);
    return (ScaleArgb2(AddArgb(weighted, diffuse)) & 0xFFFFFFu) | (alpha << 24);
}

// Three stages. R0.a selects the R1 product for the last multiply-add.
// The final combiner selects R0.rgb and R1.a with a zero fog factor.
inline constexpr std::uint32_t CombineMaskedModulate(
    std::uint32_t primary, std::uint32_t secondary, std::uint32_t t0,
    std::uint32_t t1, std::uint32_t t2) noexcept
{
    const auto r0 = ScaleArgb2(ModulateArgb(t0, t1));
    const auto r1 = ModulateArgb(t0, primary);
    const auto selected = (t2 & 0x80u) ? ModulateArgb(r1, (secondary >> 24) * 0x01010101u) : 0u;
    const auto rgb = AddArgb(r0, ModulateArgb(selected, secondary));
    return (rgb & 0xFFFFFFu) | (ScaleArgb2(r1) & 0xFF000000u);
}

inline constexpr std::uint32_t BlendSourceAlpha(
    std::uint32_t source, std::uint32_t destination) noexcept
{
    const std::uint32_t alpha = source >> 24;
    if(alpha == 0)
    {
        return destination;
    }
    if(alpha == 255)
    {
        return source;
    }
    const std::uint32_t inverseAlpha = 255u - alpha;
    std::uint32_t output = 0;
    for(int shift = 0; shift < 32; shift += 8)
    {
        const std::uint32_t sourceChannel = (source >> shift) & 0xFFu;
        const std::uint32_t destinationChannel =
            (destination >> shift) & 0xFFu;
        const std::uint32_t channel =
            (sourceChannel * alpha + destinationChannel * inverseAlpha + 127u) /
            255u;
        output |= channel << shift;
    }
    return output;
}

namespace detail
{
// All channels and the blend constant are normalized to [0,1].
inline constexpr float BlendFactor(std::uint32_t factor, float src, float dst, float sourceAlpha, float destinationAlpha, float constant, float constantAlpha) noexcept
{
    switch(factor)
    {
        case 0x0000: return 0.0f;                    // ZERO
        case 0x0001: return 1.0f;                    // ONE
        case 0x0300: return src;                     // SRC_COLOR
        case 0x0301: return 1.0f - src;              // ONE_MINUS_SRC_COLOR
        case 0x0302: return sourceAlpha;             // SRC_ALPHA
        case 0x0303: return 1.0f - sourceAlpha;      // ONE_MINUS_SRC_ALPHA
        case 0x0304: return destinationAlpha;        // DST_ALPHA
        case 0x0305: return 1.0f - destinationAlpha; // ONE_MINUS_DST_ALPHA
        case 0x0306: return dst;                     // DST_COLOR
        case 0x0307: return 1.0f - dst;              // ONE_MINUS_DST_COLOR
        case 0x8001: return constant;
        case 0x8002: return 1.0f - constant;
        case 0x8003: return constantAlpha;
        case 0x8004: return 1.0f - constantAlpha;
        case 0x0308:
        {
            return sourceAlpha < 1.0f - destinationAlpha ? sourceAlpha : 1.0f - destinationAlpha;
        } // SRC_ALPHA_SATURATE
        default: return 1.0f;
    }
}

inline constexpr std::uint32_t BlendChannel(std::uint32_t equation, float src, float dst) noexcept
{
    float result = 0.0f;
    switch(equation)
    {
        case 0x800A: result = src - dst; break;             // FUNC_SUBTRACT
        case 0x800B: result = dst - src; break;             // FUNC_REVERSE_SUBTRACT
        case 0x8007: result = src < dst ? src : dst; break; // MIN (of the pre-factored terms)
        case 0x8008: result = src > dst ? src : dst; break; // MAX
        default: result = src + dst; break;                 // FUNC_ADD
    }
    if(result <= 0.0f)
    {
        return 0;
    }
    if(result >= 1.0f)
    {
        return 255;
    }
    return static_cast<std::uint32_t>(result * 255.0f + 0.5f);
}

} // namespace detail

inline constexpr std::uint32_t BlendPixel(
    std::uint32_t source, std::uint32_t destination, std::uint32_t sourceFactor,
    std::uint32_t destinationFactor, std::uint32_t equation, std::uint32_t blendColor = 0) noexcept
{
    if(sourceFactor == 0x0302 && destinationFactor == 0x0303 && equation == 0x8006)
    {
        return BlendSourceAlpha(source, destination);
    }

    const float sourceAlpha = (source >> 24) / 255.0f;
    const float destinationAlpha = (destination >> 24) / 255.0f;
    std::uint32_t output = 0;
    for(int shift = 0; shift < 32; shift += 8)
    {
        const float src = ((source >> shift) & 0xFFu) / 255.0f;
        const float dst = ((destination >> shift) & 0xFFu) / 255.0f;
        const float constant = ((blendColor >> shift) & 0xffu) / 255.0f;
        const float constantAlpha = (blendColor >> 24) / 255.0f;
        const float sf = detail::BlendFactor(sourceFactor, src, dst, sourceAlpha, destinationAlpha, constant, constantAlpha);
        const float df = detail::BlendFactor(destinationFactor, src, dst, sourceAlpha, destinationAlpha, constant, constantAlpha);
        output |= detail::BlendChannel(equation, src * sf, dst * df) << shift;
    }
    return output;
}

inline constexpr bool CompareFragment(std::uint32_t func, std::uint32_t src, std::uint32_t dst) noexcept
{
    switch(func)
    {
        case 0x200: return false;      // NEVER
        case 0x201: return src < dst;  // LESS
        case 0x202: return src == dst; // EQUAL
        case 0x203: return src <= dst; // LEQUAL
        case 0x204: return src > dst;  // GREATER
        case 0x205: return src != dst; // NOTEQUAL
        case 0x206: return src >= dst; // GEQUAL
        default: return true;          // ALWAYS
    }
}

// Apply a stencil operation to the current 8-bit stencil value.
inline constexpr std::uint32_t ApplyStencilOp(std::uint32_t op, std::uint32_t value, std::uint32_t reference) noexcept
{
    switch(op)
    {
        case 0x0000: return 0;                               // ZERO
        case 0x1E01: return reference & 0xFF;                // REPLACE
        case 0x1E02: return value < 0xFF ? value + 1 : 0xFF; // INCR (saturate)
        case 0x1E03: return value > 0 ? value - 1 : 0;       // DECR (saturate)
        case 0x150A: return (~value) & 0xFF;                 // INVERT
        case 0x8507: return (value + 1) & 0xFF;              // INCR_WRAP
        case 0x8508: return (value - 1) & 0xFF;              // DECR_WRAP
        default: return value;                               // KEEP
    }
}

inline void StretchSurfaceRowsNearest(
    const std::uint32_t* source, std::size_t sourcePitchPixels,
    std::size_t sourceWidth, std::size_t sourceHeight,
    std::uint32_t* destination, std::size_t destinationPitchPixels,
    std::size_t destinationWidth) noexcept
{
    if(source == nullptr || destination == nullptr || sourceWidth == 0 ||
       sourceHeight == 0 || sourcePitchPixels < sourceWidth ||
       destinationWidth == 0 || destinationPitchPixels < destinationWidth)
    {
        return;
    }

    for(std::size_t y = 0; y < sourceHeight; ++y)
    {
        const std::uint32_t* sourceRow = source + y * sourcePitchPixels;
        std::uint32_t* destinationRow =
            destination + y * destinationPitchPixels;
        if(sourceWidth == destinationWidth)
        {
            // AA1 already has one resolved color per logical pixel.
            std::memmove(destinationRow, sourceRow, sourceWidth * sizeof(*sourceRow));
            continue;
        }
        for(std::size_t x = 0; x < destinationWidth; ++x)
        {
            destinationRow[x] =
                sourceRow[(x * sourceWidth) / destinationWidth];
        }
    }
}

struct SurfaceClear
{
    std::uint32_t attachments; // Host color, depth and stencil bits.
    std::uint32_t drawChannels; // RGBA write mask for a partial color clear.
};

inline constexpr SurfaceClear PlanSurfaceClear(std::uint32_t flags) noexcept
{
    const auto channels = (flags >> 4u) & 15u;
    return { ((flags & 3u) << 1u) | (channels == 15u ? 1u : 0u), channels == 15u ? 0u : channels };
}

struct RasterBounds
{
    int minX;
    int minY;
    int maxX;
    int maxY;

    [[nodiscard]] constexpr bool Empty() const noexcept
    {
        return minX >= maxX || minY >= maxY;
    }
};

inline constexpr RasterBounds IntersectRasterBounds(
    RasterBounds bounds, RasterBounds clip) noexcept
{
    if(bounds.minX < clip.minX)
    {
        bounds.minX = clip.minX;
    }
    if(bounds.minY < clip.minY)
    {
        bounds.minY = clip.minY;
    }
    if(bounds.maxX > clip.maxX)
    {
        bounds.maxX = clip.maxX;
    }
    if(bounds.maxY > clip.maxY)
    {
        bounds.maxY = clip.maxY;
    }
    return bounds;
}

struct AffineQuadSpan
{
    float value;
    float step;
};

inline constexpr bool CanUseAffineQuadInterpolation(
    float topLeft, float topRight, float bottomRight, float bottomLeft) noexcept
{
    const auto sameWeight = [](float a, float b)
    {
        const float difference = a - b;
        return difference > -1.0e-6f && difference < 1.0e-6f;
    };
    return (topLeft > 1.0e-9f || topLeft < -1.0e-9f) &&
           sameWeight(topLeft, topRight) &&
           sameWeight(topLeft, bottomRight) &&
           sameWeight(topLeft, bottomLeft);
}

inline constexpr AffineQuadSpan BuildAffineQuadSpan(
    float topLeft, float topRight, float bottomRight, float bottomLeft,
    float y, float firstX, float xStep) noexcept
{
    const float left = topLeft + (bottomLeft - topLeft) * y;
    const float right = topRight + (bottomRight - topRight) * y;
    return { left + (right - left) * firstX, (right - left) * xStep };
}

inline constexpr int MapRegisterCombinerOutput(
    int value, std::uint32_t flags) noexcept
{
    switch(flags & 0x38u)
    {
        case 0x08u: value -= 128; break;
        case 0x10u: value *= 2; break;
        case 0x18u: value = (value - 128) * 2; break;
        case 0x20u: value *= 4; break;
        case 0x30u: value /= 2; break;
        default: break;
    }
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

inline constexpr int SelectRegisterCombinerOutput(
    int ab, int cd, std::uint32_t output, int previous) noexcept
{
    const std::uint32_t flags = output >> 12;
    int result = previous;
    if(((output >> 4) & 0x0Fu) == 0x0Cu)
    {
        result = MapRegisterCombinerOutput(ab, flags);
    }
    if((output & 0x0Fu) == 0x0Cu)
    {
        result = MapRegisterCombinerOutput(cd, flags);
    }
    if(((output >> 8) & 0x0Fu) == 0x0Cu)
    {
        result = MapRegisterCombinerOutput(ab + cd, flags);
    }
    return result;
}

struct FinalCombinerRegisters
{
    std::uint32_t constant0 = 0;
    std::uint32_t constant1 = 0;
    std::uint32_t fog = 0;
    std::uint32_t primary = 0;
    std::uint32_t secondary = 0;
    std::uint32_t texture0 = 0;
    std::uint32_t texture1 = 0;
    std::uint32_t texture2 = 0;
    std::uint32_t texture3 = 0;
    std::uint32_t r0 = 0;
    std::uint32_t r1 = 0;
};

namespace detail
{

inline constexpr int ClampColor(int value) noexcept
{
    return value < 0 ? 0 : (value > 255 ? 255 : value);
}

inline constexpr int PackedChannel(std::uint32_t color, int component) noexcept
{
    const int shift = component == 0 ? 16 : (component == 1 ? 8 : (component == 2 ? 0 : 24));
    return static_cast<int>((color >> shift) & 0xFFu);
}

inline constexpr std::uint32_t FinalCombinerRegister(
    const FinalCombinerRegisters& registers, unsigned index) noexcept
{
    switch(index)
    {
        case 0x01: return registers.constant0;
        case 0x02: return registers.constant1;
        case 0x03: return registers.fog;
        case 0x04: return registers.primary;
        case 0x05: return registers.secondary;
        case 0x08: return registers.texture0;
        case 0x09: return registers.texture1;
        case 0x0A: return registers.texture2;
        case 0x0B: return registers.texture3;
        case 0x0C: return registers.r0;
        case 0x0D: return registers.r1;
        default: return 0;
    }
}

inline constexpr int MapFinalCombinerInput(int value, unsigned mapping) noexcept
{
    const int unsignedValue = value < 0 ? 0 : value;
    switch(mapping)
    {
        case 0x01: return 255 - unsignedValue;
        case 0x02: return unsignedValue * 2 - 255;
        case 0x03: return 255 - unsignedValue * 2;
        case 0x04: return unsignedValue - 128;
        case 0x05: return 128 - unsignedValue;
        case 0x06: return value;
        case 0x07: return -value;
        default: return unsignedValue;
    }
}

inline constexpr int FinalCombinerInput(
    unsigned input, int component, const FinalCombinerRegisters& registers,
    const int* colorSum, const int* efProduct) noexcept
{
    const unsigned index = input & 0x0Fu;
    int value = 0;
    if(index == 0x0E && component < 3)
    {
        value = colorSum[component];
    }
    else if(index == 0x0F && component < 3)
    {
        value = efProduct[component];
    }
    else
    {
        const bool alpha = (input & 0x10u) != 0;
        const int sourceComponent = alpha ? 3 : (component < 3 ? component : 2);
        value = PackedChannel(FinalCombinerRegister(registers, index),
                              sourceComponent);
    }
    return MapFinalCombinerInput(value, (input >> 5) & 0x07u);
}

} // namespace detail

// NV2A final combiner: rgb = A*B + (1-A)*C + D, alpha = G. E/F form
// EF_PROD, while the low byte of inputsEfg configures the V1+R0 color sum.
inline constexpr std::uint32_t RunFinalCombiner(
    std::uint32_t inputsAbcd, std::uint32_t inputsEfg,
    const FinalCombinerRegisters& registers) noexcept
{
    const unsigned eInput = (inputsEfg >> 24) & 0xFFu;
    const unsigned fInput = (inputsEfg >> 16) & 0xFFu;
    const unsigned gInput = (inputsEfg >> 8) & 0xFFu;
    const unsigned settings = inputsEfg & 0xFFu;
    int colorSum[3] = {};
    int efProduct[3] = {};
    const int unused[3] = {};

    for(int component = 0; component < 3; ++component)
    {
        int secondary = detail::PackedChannel(registers.secondary, component);
        int r0 = detail::PackedChannel(registers.r0, component);
        if((settings & 0x40u) != 0)
        {
            secondary = 255 - secondary;
        }
        if((settings & 0x20u) != 0)
        {
            r0 = 255 - r0;
        }
        colorSum[component] = secondary + r0;
        if((settings & 0x80u) != 0)
        {
            colorSum[component] = detail::ClampColor(colorSum[component]);
        }

        const int e = detail::FinalCombinerInput(
            eInput, component, registers, unused, unused);
        const int f = detail::FinalCombinerInput(
            fInput, component, registers, unused, unused);
        efProduct[component] = (e * f) / 255;
    }

    std::uint32_t output = 0;
    for(int component = 0; component < 3; ++component)
    {
        const int a = detail::FinalCombinerInput(
            (inputsAbcd >> 24) & 0xFFu, component, registers, colorSum,
            efProduct);
        const int b = detail::FinalCombinerInput(
            (inputsAbcd >> 16) & 0xFFu, component, registers, colorSum,
            efProduct);
        const int c = detail::FinalCombinerInput(
            (inputsAbcd >> 8) & 0xFFu, component, registers, colorSum,
            efProduct);
        const int d = detail::FinalCombinerInput(
            inputsAbcd & 0xFFu, component, registers, colorSum, efProduct);
        const int value = detail::ClampColor(
            (a * b + (255 - a) * c) / 255 + d);
        const int shift = component == 0 ? 16 : (component == 1 ? 8 : 0);
        output |= static_cast<std::uint32_t>(value) << shift;
    }

    const int alpha = detail::ClampColor(detail::FinalCombinerInput(
        gInput, 3, registers, colorSum, efProduct));
    return output | (static_cast<std::uint32_t>(alpha) << 24);
}

} // namespace cxbx::nv2a
