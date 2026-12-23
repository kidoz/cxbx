// The unlit fixed-function vertex transform for the emulator-owned render
// path.
//
// The Xbox fixed-function stage turns an FVF position into clip coordinates
// with the row-vector chain v * WORLD * VIEW * PROJECTION, then maps them
// through the viewport. The emulator-owned device has no such stage, so the
// HLE draw calls run this arithmetic on the CPU and hand the backend the
// screen-space vertices it draws. Nothing here is specific to a draw call or
// to guest types: one implementation serves all four, and the host tests pin
// it.
//
// Not modeled: lighting (callers refuse a lit draw) and texcoord sets beyond
// the first. Nothing clips against the near plane: a vertex behind the eye
// keeps its negative clip w, as this transform always has. A vertex whose
// clip w is not finite is parked outside every target, so it takes no
// visible part in a primitive.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace cxbx::d3d
{

// The D3DFVF bits the unlit transform reads.
inline constexpr std::uint32_t FixedFunctionFvfXyz = 0x002u;
inline constexpr std::uint32_t FixedFunctionFvfXyzRhw = 0x004u;
inline constexpr std::uint32_t FixedFunctionFvfNormal = 0x010u;
inline constexpr std::uint32_t FixedFunctionFvfPSize = 0x020u;
inline constexpr std::uint32_t FixedFunctionFvfDiffuse = 0x040u;
inline constexpr std::uint32_t FixedFunctionFvfSpecular = 0x080u;
inline constexpr std::uint32_t FixedFunctionFvfTexCountShift = 8u;
inline constexpr std::uint32_t FixedFunctionFvfTexCountMask = 0xFu;
inline constexpr std::uint32_t FixedFunctionFvfTexCoordSizeShift = 16u;

// A field the layout does not carry.
inline constexpr std::uint32_t FixedFunctionNoField = 0xFFFFFFFFu;

// The backend's texcoord-layout codes (see the renderer's vertex contract).
inline constexpr std::uint32_t FixedFunctionTexCoordVec2 = 0u;
inline constexpr std::uint32_t FixedFunctionTexCoordVec3 = 3u;
inline constexpr std::uint32_t FixedFunctionTexCoordVec4 = 5u;

// Where a vertex with no usable clip w is parked: outside every target.
inline constexpr float FixedFunctionOffScreen = -1.0e9f;

// Texcoord floats in one set, from the FVF's two-bit size code (the Xbox
// encoding is not the PC one): 3 -> 1, 0 -> 2, 1 -> 3, 2 -> 4.
inline constexpr std::uint32_t FixedFunctionTexCoordFloats(
    std::uint32_t sizeCode) noexcept
{
    return sizeCode == 3u ? 1u : sizeCode + 2u;
}

// Where the fields of one unlit fixed-function vertex sit: the position at
// 0, then NORMAL, POINTSIZE, DIFFUSE, SPECULAR and the texcoord sets, in FVF
// order. Stride is the FVF's own size; a stream may pad it.
struct FixedFunctionSource
{
    std::uint32_t Stride;
    std::uint32_t DiffuseOffset;
    std::uint32_t TexCoordOffset;
    std::uint32_t TexCoordFloats; // of set 0; 0 when there is none
};

// A declaration-only handle uses the fixed-function register assignments.
// The unlit path consumes position, diffuse and UV0. Account for the other
// attributes in the stride, including Xbox packed normals (one DWORD).
inline bool FixedFunctionDeclaration(std::span<const std::uint32_t> tokens,
                                     FixedFunctionSource& source) noexcept
{
    if(tokens.size() < 3 || tokens.front() != 0x20000000u || // stream 0
       tokens[1] != 0x40320000u || tokens.back() != 0xFFFFFFFFu) // float3 v0
        return false;
    FixedFunctionSource layout{ 12, FixedFunctionNoField, FixedFunctionNoField, 0 };
    std::uint32_t seen = 0;
    for(auto token : tokens.subspan(2, tokens.size() - 3))
    {
        const auto reg = token & 0xFu;
        if((token & 0xFF00FFF0u) != 0x40000000u || (seen & (1u << reg)))
            return false;
        seen |= 1u << reg;
        const auto type = (token >> 16) & 0xFFu;
        if(reg == 2 && (type == 0x16 || type == 0x32))
            layout.Stride += type == 0x16 ? 4 : 12;
        else if((reg == 3 || reg == 4) && type == 0x40)
        {
            if(reg == 3)
                layout.DiffuseOffset = layout.Stride;
            layout.Stride += 4;
        }
        else if(reg == 9 && type == 0x22)
        {
            layout.TexCoordOffset = layout.Stride;
            layout.TexCoordFloats = 2;
            layout.Stride += 8;
        }
        else if(reg >= 10 && reg <= 12 && (type == 0x16 || type == 0x22))
            layout.Stride += type == 0x16 ? 4 : 8;
        else
            return false;
    }
    source = layout;
    return true;
}

// XYZ and XYZRHW share the same optional fields. A pretransformed
// stream keeps them in place, including the specular colour before UVs.
inline bool FixedFunctionSourceLayout(std::uint32_t fvf,
                                      FixedFunctionSource& source) noexcept
{
    const bool screenSpace = (fvf & FixedFunctionFvfXyzRhw) != 0;
    if(!screenSpace && (fvf & FixedFunctionFvfXyz) == 0)
    {
        return false;
    }
    FixedFunctionSource layout = {};
    std::uint32_t offset = screenSpace ? 16u : 12u;
    if((fvf & FixedFunctionFvfNormal) != 0)
    {
        offset += 12;
    }
    if((fvf & FixedFunctionFvfPSize) != 0)
    {
        offset += 4;
    }
    if((fvf & FixedFunctionFvfDiffuse) != 0)
    {
        layout.DiffuseOffset = offset;
        offset += 4;
    }
    else
    {
        layout.DiffuseOffset = FixedFunctionNoField;
    }
    if((fvf & FixedFunctionFvfSpecular) != 0)
    {
        offset += 4;
    }

    layout.TexCoordOffset = FixedFunctionNoField;
    const std::uint32_t texCoordSets =
        (fvf >> FixedFunctionFvfTexCountShift) & FixedFunctionFvfTexCountMask;
    if(texCoordSets > 8)
    {
        return false;
    }
    for(std::uint32_t set = 0; set < texCoordSets; ++set)
    {
        const std::uint32_t floats = FixedFunctionTexCoordFloats(
            (fvf >> (FixedFunctionFvfTexCoordSizeShift + 2u * set)) & 3u);
        if(set == 0)
        {
            if(floats == 1u)
            {
                return false;
            }
            layout.TexCoordOffset = offset;
            layout.TexCoordFloats = floats;
        }
        offset += floats * 4u;
    }

    layout.Stride = offset;
    source = layout;
    return true;
}

inline bool FixedFunctionUnlitSource(std::uint32_t fvf,
                                     FixedFunctionSource& source) noexcept
{
    return (fvf & FixedFunctionFvfXyzRhw) == 0 && FixedFunctionSourceLayout(fvf, source);
}

// Row-major 4x4 in D3DMATRIX order ([row][column]; row vectors multiply
// from the left).
struct FixedFunctionMatrix
{
    float M[4][4];
};

struct FixedFunctionViewport
{
    float X;
    float Y;
    float Width;
    float Height;
    float MinZ;
    float MaxZ;
};

// world * view * projection.
inline FixedFunctionMatrix FixedFunctionComposite(
    const FixedFunctionMatrix& world, const FixedFunctionMatrix& view,
    const FixedFunctionMatrix& projection) noexcept
{
    const FixedFunctionMatrix* stage = &world;
    const FixedFunctionMatrix* chain[2] = { &view, &projection };
    FixedFunctionMatrix composite = {};
    for(int stageIndex = 0; stageIndex < 2; ++stageIndex)
    {
        const FixedFunctionMatrix* next = chain[stageIndex];
        FixedFunctionMatrix result = {};
        for(int row = 0; row < 4; ++row)
        {
            for(int column = 0; column < 4; ++column)
            {
                float sum = 0.0f;
                for(int k = 0; k < 4; ++k)
                {
                    sum += stage->M[row][k] * next->M[k][column];
                }
                result.M[row][column] = sum;
            }
        }
        composite = result;
        stage = &composite;
    }
    return composite;
}

// The screen-space layout the transform writes and the backend draws:
// position (x, y, z, rhw) at 0, the diffuse colour, then texcoord set 0.
struct FixedFunctionStream
{
    std::uint32_t Stride;
    std::uint32_t DiffuseOffset;
    std::uint32_t TexCoordOffset;
    std::uint32_t TexCoordSets; // the backend's code
};

inline constexpr FixedFunctionStream FixedFunctionOutputStream(
    const FixedFunctionSource& source) noexcept
{
    const bool hasDiffuse = source.DiffuseOffset != FixedFunctionNoField;
    const bool hasTexCoord = source.TexCoordFloats != 0;
    std::uint32_t texCoordSets = FixedFunctionTexCoordVec2;
    if(source.TexCoordFloats == 3u)
    {
        texCoordSets = FixedFunctionTexCoordVec3;
    }
    else if(source.TexCoordFloats == 4u)
    {
        texCoordSets = FixedFunctionTexCoordVec4;
    }
    return {
        16u + (hasDiffuse ? 4u : 0u) + source.TexCoordFloats * 4u,
        hasDiffuse ? 16u : FixedFunctionNoField,
        hasTexCoord ? (hasDiffuse ? 20u : 16u) : FixedFunctionNoField,
        texCoordSets,
    };
}

struct FixedFunctionTransformResult
{
    FixedFunctionStream Stream;
    std::uint32_t Unusable; // vertices parked off screen
};

// True when a float is finite (NaN and infinity compare unequal to zero
// against themselves).
inline bool FixedFunctionIsFinite(float value) noexcept
{
    return value == value && value - value == 0.0f;
}

// D3D scales an untransformed point by its eye-space distance, then
// clamps the result in pixels. The projection's clip W alone misses
// the distance of off-axis particles.
struct FixedFunctionPointSprite
{
    FixedFunctionMatrix WorldView{};
    float Size = 1.0f;
    float Minimum = 1.0f;
    float Maximum = 64.0f;
    bool Scale = false;
    float A = 1.0f;
    float B = 0.0f;
    float C = 0.0f;

    float Diameter(float x, float y, float z, float height) const noexcept
    {
        float size = Size;
        if(Scale)
        {
            float squared = 0.0f;
            for(int i = 0; i < 3; ++i)
            {
                const float axis = x * WorldView.M[0][i] + y * WorldView.M[1][i] +
                                   z * WorldView.M[2][i] + WorldView.M[3][i];
                squared += axis * axis;
            }
            const float attenuation = A + B * std::sqrt(squared) + C * squared;
            size = attenuation > 0.0f ? height * size / std::sqrt(attenuation) : Maximum;
        }
        size = std::fmin(Maximum, std::fmax(Minimum, size));
        return FixedFunctionIsFinite(size) && size > 1.0f ? size : 1.0f;
    }
};

// Transforms vertexCount vertices of `source` layout, `stride` bytes apart,
// from `vertices` into `output` (outputCapacity bytes). False when nothing
// could be drawn: no vertices, a stride below the FVF's size, or an output
// block too small for the records. `vertices` may be null only when
// vertexCount is zero.
inline bool FixedFunctionTransformVertices(
    const FixedFunctionMatrix& composite, const FixedFunctionViewport& viewport,
    const FixedFunctionSource& source, std::uint32_t stride,
    const std::uint8_t* vertices, std::uint32_t vertexCount,
    std::uint8_t* output, std::size_t outputCapacity,
    FixedFunctionTransformResult& result,
    const FixedFunctionPointSprite* sprite = nullptr) noexcept
{
    FixedFunctionStream stream = FixedFunctionOutputStream(source);
    if(sprite)
    {
        stream.Stride += sizeof(float);
    }
    result = { stream, 0 };
    if(vertexCount == 0)
    {
        return false;
    }
    if(vertices == nullptr || output == nullptr ||
       stride < source.Stride)
    {
        return false;
    }
    if(static_cast<std::size_t>(vertexCount) * stream.Stride > outputCapacity)
    {
        return false;
    }

    const bool hasDiffuse = source.DiffuseOffset != FixedFunctionNoField;
    const bool hasTexCoord = source.TexCoordFloats != 0;
    for(std::uint32_t vertex = 0; vertex < vertexCount; ++vertex)
    {
        const std::uint8_t* in =
            vertices + static_cast<std::size_t>(vertex) * stride;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        std::memcpy(&x, in, sizeof(x));
        std::memcpy(&y, in + 4, sizeof(y));
        std::memcpy(&z, in + 8, sizeof(z));

        float clip[4] = {};
        for(int column = 0; column < 4; ++column)
        {
            clip[column] = x * composite.M[0][column] +
                           y * composite.M[1][column] +
                           z * composite.M[2][column] + composite.M[3][column];
        }

        // The D3D viewport mapping: x and y from NDC's [-1, 1] into the
        // viewport's pixels (y turns from up-positive to down-positive), z
        // to [MinZ, MaxZ].
        float w = clip[3];
        if(w > -1.0e-8f && w < 1.0e-8f)
        {
            w = w < 0.0f ? -1.0e-8f : 1.0e-8f;
        }
        float screen[3] = { FixedFunctionOffScreen, FixedFunctionOffScreen,
                            FixedFunctionOffScreen };
        float rhw = 0.0f;
        if(FixedFunctionIsFinite(w))
        {
            const float ndcX = clip[0] / w;
            const float ndcY = clip[1] / w;
            const float ndcZ = clip[2] / w;
            screen[0] = viewport.X +
                        (ndcX + 1.0f) * viewport.Width / 2.0f;
            screen[1] = viewport.Y +
                        (1.0f - ndcY) * viewport.Height / 2.0f;
            screen[2] = viewport.MinZ +
                        ndcZ * (viewport.MaxZ - viewport.MinZ);
            rhw = 1.0f / w;
            if(!FixedFunctionIsFinite(screen[0]) ||
               !FixedFunctionIsFinite(screen[1]) ||
               !FixedFunctionIsFinite(screen[2]) ||
               !FixedFunctionIsFinite(rhw))
            {
                screen[0] = screen[1] = screen[2] = FixedFunctionOffScreen;
                rhw = 0.0f;
                ++result.Unusable;
            }
        }
        else
        {
            ++result.Unusable;
        }

        std::uint8_t* out =
            output + static_cast<std::size_t>(vertex) * stream.Stride;
        std::memcpy(out, screen, sizeof(screen));
        std::memcpy(out + 12, &rhw, sizeof(rhw));
        if(sprite)
        {
            const float diameter = sprite->Diameter(x, y, z, viewport.Height);
            std::memcpy(out + stream.Stride - sizeof(float), &diameter, sizeof(diameter));
        }
        if(hasDiffuse)
        {
            std::memcpy(out + stream.DiffuseOffset, in + source.DiffuseOffset,
                        4u);
        }
        if(hasTexCoord)
        {
            std::memcpy(out + stream.TexCoordOffset,
                        in + source.TexCoordOffset,
                        source.TexCoordFloats * 4u);
        }
    }
    return true;
}

} // namespace cxbx::d3d
