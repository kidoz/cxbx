#include "hw/nv2a_pgraph_vertex_state.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>

namespace cxbx::nv2a
{

namespace
{

constexpr std::uint32_t VertexMethodStride = 4u;
constexpr std::uint32_t VertexMethodSpan =
    PgraphVertexAttributeCount * VertexMethodStride;

bool DecodeVertexAttribute(
    std::uint32_t method, std::uint32_t baseMethod,
    std::uint32_t& attribute) noexcept
{
    if(method < baseMethod || method >= baseMethod + VertexMethodSpan)
    {
        return false;
    }

    attribute = (method - baseMethod) / VertexMethodStride;
    return true;
}

std::uint32_t VertexAttributeWords(const PgraphVertexAttributeFetch& fetch) noexcept
{
    const auto count = std::min(fetch.componentCount, PgraphVertexAttributeComponentCount);
    if(fetch.type == 2u)
        return count;
    // S1 and S32K store two signed short components per word.
    if((fetch.type == 1u || fetch.type == 5u) && count > 2u)
        return 2u;
    return 1u;
}

std::uint32_t ReadVertexAttributeWord(
    const PgraphVertexAttributeBytes& bytes,
    std::uint32_t component) noexcept
{
    const std::uint32_t offset = component * sizeof(std::uint32_t);
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8u) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16u) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24u);
}

std::uint32_t PackPgraphFloatColorComponent(float component) noexcept
{
    // Preserve the established truncate-after-bias and low-byte-mask policy.
    // NOLINTNEXTLINE(bugprone-incorrect-roundings)
    return static_cast<std::uint32_t>(component * 255.0f + 0.5f) & 0xFFu;
}

std::uint32_t BuildLowComponentMask(
    std::uint32_t componentCount) noexcept
{
    if(componentCount == 0)
    {
        return 0;
    }
    return (1u << componentCount) - 1u;
}

std::uint32_t GetPgraphVertexReadByteCount(
    std::uint32_t componentMask) noexcept
{
    for(std::uint32_t component =
            PgraphVertexAttributeComponentCount;
        component > 0; --component)
    {
        if((componentMask & (1u << (component - 1u))) != 0)
        {
            return component * sizeof(std::uint32_t);
        }
    }
    return 0;
}

} // namespace

bool ApplyPgraphVertexStateMethod(
    PgraphVertexState& state, std::uint32_t method,
    std::uint32_t data) noexcept
{
    method &= 0x1FFCu;
    if(method == PgraphVertexMethod::SetContextDmaVertexA)
    {
        state.contextDmaVertex = data;
        return true;
    }

    std::uint32_t attribute = 0;
    if(DecodeVertexAttribute(
           method, PgraphVertexMethod::SetVertexDataArrayOffset0,
           attribute))
    {
        state.arrays[attribute].offset = data;
        return true;
    }
    if(DecodeVertexAttribute(
           method, PgraphVertexMethod::SetVertexDataArrayFormat0,
           attribute))
    {
        state.arrays[attribute].format = data;
        return true;
    }

    return false;
}

std::uint32_t GetPgraphVertexComponentSize(std::uint32_t type) noexcept
{
    switch(type)
    {
        case 0: // UB_D3D
        case 4: // UB_OGL
            return 1;
        case 1: // S1
        case 5: // S32K
            return 2;
        case 2: // F
        case 6: // CMP
            return 4;
        default:
            return 0;
    }
}

bool BuildPgraphInlineVertexLayout(
    const PgraphVertexState& state, PgraphVertexLayout& layout) noexcept
{
    PgraphVertexLayout candidate{};
    candidate.vertexState = state;
    candidate.offsets.fill(PgraphVertexLayoutUnusedOffset);

    std::uint32_t offset = 0;
    for(std::uint32_t attribute = 0;
        attribute < PgraphVertexAttributeCount; ++attribute)
    {
        const PgraphVertexArrayFormat format =
            DecodePgraphVertexArrayFormat(state.arrays[attribute].format);
        if(format.componentCount == 0)
        {
            continue;
        }

        const std::uint32_t componentSize =
            GetPgraphVertexComponentSize(format.type);
        if(componentSize == 0 || format.componentCount > 4 ||
           (format.type == 6 && format.componentCount != 1))
        {
            return false;
        }

        offset =
            (offset + componentSize - 1u) & ~(componentSize - 1u);
        candidate.offsets[attribute] = offset;
        offset += componentSize * format.componentCount;
        offset =
            (offset + componentSize - 1u) & ~(componentSize - 1u);
    }

    if(offset == 0)
    {
        return false;
    }

    candidate.stride = offset;
    layout = candidate;
    return true;
}

PgraphVertexLayout BuildPgraphImmediateVertexLayout(
    const PgraphVertexState& state,
    const std::array<std::uint32_t, PgraphVertexAttributeCount>&
        immediateFormats) noexcept
{
    PgraphVertexLayout layout{};
    layout.vertexState = state;
    layout.offsets.fill(PgraphVertexLayoutUnusedOffset);
    layout.stride = PgraphImmediateVertexStride;

    for(std::uint32_t attribute = 0;
        attribute < PgraphVertexAttributeCount; ++attribute)
    {
        const std::uint32_t format = immediateFormats[attribute];
        layout.vertexState.arrays[attribute].format = format;
        if(format != 0)
        {
            layout.offsets[attribute] =
                attribute * PgraphImmediateVertexAttributeStride;
        }
    }

    return layout;
}

PgraphVertexFetchPlan BuildPgraphVertexFetchPlan(
    const PgraphVertexState& state) noexcept
{
    PgraphVertexFetchPlan plan{};
    plan.contextDmaVertex = state.contextDmaVertex;

    for(std::uint32_t attribute = 0;
        attribute < PgraphVertexAttributeCount; ++attribute)
    {
        const PgraphVertexArrayState& array = state.arrays[attribute];
        const PgraphVertexArrayFormat format =
            DecodePgraphVertexArrayFormat(array.format);
        plan.attributes[attribute] = {
            PgraphVertexFetchSource::VertexArray,
            array.offset,
            format.stride,
            array.format,
            format.type,
            format.componentCount,
        };
    }

    return plan;
}

PgraphVertexFetchPlan BuildPgraphInlineVertexFetchPlan(
    const PgraphVertexLayout& layout) noexcept
{
    PgraphVertexFetchPlan plan{};
    plan.contextDmaVertex = layout.vertexState.contextDmaVertex;

    for(std::uint32_t attribute = 0;
        attribute < PgraphVertexAttributeCount; ++attribute)
    {
        const PgraphVertexArrayState& array =
            layout.vertexState.arrays[attribute];
        const PgraphVertexArrayFormat format =
            DecodePgraphVertexArrayFormat(array.format);
        const bool enabled =
            layout.offsets[attribute] != PgraphVertexLayoutUnusedOffset;
        plan.attributes[attribute] = {
            enabled ? PgraphVertexFetchSource::Inline
                    : PgraphVertexFetchSource::Disabled,
            layout.offsets[attribute],
            enabled ? layout.stride : format.stride,
            array.format,
            format.type,
            format.componentCount,
        };
    }

    return plan;
}

PgraphVertexFetchOffset CalculatePgraphVertexFetchOffset(
    const PgraphVertexAttributeFetch& fetch,
    std::uint32_t vertexIndex) noexcept
{
    if(fetch.source != PgraphVertexFetchSource::VertexArray &&
       fetch.source != PgraphVertexFetchSource::Inline)
    {
        return {};
    }

    constexpr std::uint32_t MaximumOffset =
        std::numeric_limits<std::uint32_t>::max();
    if(fetch.stride != 0 &&
       vertexIndex > (MaximumOffset - fetch.offset) / fetch.stride)
    {
        return {};
    }

    return {
        true,
        fetch.offset + vertexIndex * fetch.stride,
    };
}

PgraphVertexAttributeReadPlan BuildPgraphVertexAttributeReadPlan(
    const PgraphVertexAttributeFetch& fetch,
    PgraphVertexAttributeReadPurpose purpose) noexcept
{
    switch(purpose)
    {
        case PgraphVertexAttributeReadPurpose::VertexProgram:
        {
            const auto componentCount = VertexAttributeWords(fetch);
            return {
                BuildLowComponentMask(componentCount),
                componentCount,
                0,
            };
        }
        case PgraphVertexAttributeReadPurpose::FixedPosition:
        {
            const std::uint32_t componentCount =
                fetch.componentCount >= 4u
                    ? 4u
                    : (fetch.componentCount >= 3u ? 3u : 2u);
            return {
                BuildLowComponentMask(componentCount),
                componentCount,
                0,
            };
        }
        case PgraphVertexAttributeReadPurpose::FixedDiffuse:
            if(fetch.type == 2u)
            {
                return { 0xFu, 4u, 0 };
            }
            return { 0x1u, 1u, 0xFFu };
        case PgraphVertexAttributeReadPurpose::FixedTexture:
            if(fetch.componentCount >= 4u)
            {
                return { 0xBu, 4u, 0 };
            }
            return { 0x3u, 2u, 0 };
    }

    return {};
}

PgraphVertexAttributeBytes InitializePgraphVertexAttributeBytes(
    const PgraphVertexAttributeReadPlan& plan) noexcept
{
    PgraphVertexAttributeBytes bytes{};
    bytes.fill(plan.initialByte);
    return bytes;
}

bool ReadInlineVertexAttribute(
    std::span<const std::uint8_t> batch,
    const PgraphVertexAttributeFetchRequest& request,
    PgraphVertexAttributeBytes& bytes) noexcept
{
    const auto offset = request.fetchOffset.relativeByteOffset;
    const auto& plan = request.accessPlan.readPlan;
    if(!request.fetchOffset.valid || offset > batch.size() ||
       GetPgraphVertexReadByteCount(plan.componentMask) > batch.size() - offset)
    {
        return false;
    }
    bytes.fill(plan.initialByte);
    for(std::uint32_t i = 0; i < PgraphVertexAttributeComponentCount; ++i)
    {
        if((plan.componentMask & (1u << i)) != 0)
        {
            const auto start = i * sizeof(std::uint32_t);
            std::memcpy(bytes.data() + start, batch.data() + offset + start,
                        sizeof(std::uint32_t));
        }
    }
    return true;
}

PgraphVertexAttributeByteSpan BuildPgraphVertexAttributeByteSpan(
    const PgraphVertexAttributeFetch& fetch,
    const PgraphVertexAttributeReadPlan& readPlan) noexcept
{
    const std::uint32_t captureByteCount = VertexAttributeWords(fetch) * sizeof(std::uint32_t);
    return {
        captureByteCount,
        std::max(
            captureByteCount,
            GetPgraphVertexReadByteCount(readPlan.componentMask)),
    };
}

PgraphVertexAttributeAccessPlan BuildPgraphVertexAttributeAccessPlan(
    const PgraphVertexAttributeFetch& fetch,
    PgraphVertexAttributeReadPurpose purpose) noexcept
{
    const PgraphVertexAttributeReadPlan readPlan =
        BuildPgraphVertexAttributeReadPlan(fetch, purpose);
    return {
        readPlan,
        BuildPgraphVertexAttributeByteSpan(fetch, readPlan),
    };
}

PgraphVertexAttributeFetchRequest BuildPgraphVertexAttributeFetchRequest(
    const PgraphVertexAttributeFetch& fetch,
    std::uint32_t vertexIndex,
    PgraphVertexAttributeReadPurpose purpose) noexcept
{
    const PgraphVertexFetchOffset fetchOffset =
        CalculatePgraphVertexFetchOffset(fetch, vertexIndex);
    if(!fetchOffset.valid)
    {
        return {};
    }

    return {
        fetch.source,
        fetchOffset,
        BuildPgraphVertexAttributeAccessPlan(fetch, purpose),
    };
}

PgraphVertexAttributeValue DecodePgraphFloatVertexAttribute(
    const PgraphVertexAttributeBytes& bytes,
    std::uint32_t componentCount) noexcept
{
    PgraphVertexAttributeValue value{};
    if(componentCount > PgraphVertexAttributeComponentCount)
    {
        componentCount = PgraphVertexAttributeComponentCount;
    }

    for(std::uint32_t component = 0; component < componentCount;
        ++component)
    {
        value.components[component] = std::bit_cast<float>(
            ReadVertexAttributeWord(bytes, component));
    }
    return value;
}

PgraphVertexAttributeValue DecodePgraphPackedColorVertexAttribute(
    const PgraphVertexAttributeBytes& bytes) noexcept
{
    PgraphVertexAttributeValue value{};
    value.packedColor = ReadVertexAttributeWord(bytes, 0);
    value.components[0] =
        static_cast<float>((value.packedColor >> 16u) & 0xFFu) / 255.0f;
    value.components[1] =
        static_cast<float>((value.packedColor >> 8u) & 0xFFu) / 255.0f;
    value.components[2] =
        static_cast<float>(value.packedColor & 0xFFu) / 255.0f;
    value.components[3] =
        static_cast<float>((value.packedColor >> 24u) & 0xFFu) / 255.0f;
    return value;
}

PgraphVertexAttributeValue DecodePgraphVertexAttribute(
    const PgraphVertexAttributeFetch& fetch,
    const PgraphVertexAttributeBytes& bytes) noexcept
{
    if(fetch.type == 2u)
    {
        return DecodePgraphFloatVertexAttribute(
            bytes, fetch.componentCount);
    }
    if(fetch.type == 1u || fetch.type == 5u)
    {
        PgraphVertexAttributeValue value{};
        for(unsigned i = 0; i < std::min(fetch.componentCount, PgraphVertexAttributeComponentCount); ++i)
        {
            std::int16_t word;
            std::memcpy(&word, bytes.data() + i * sizeof(word), sizeof(word));
            value.components[i] = fetch.type == 5u ? static_cast<float>(word) : std::max(-1.0f, static_cast<float>(word) / 32767.0f);
        }
        return value;
    }
    if(fetch.type == 4u)
    {
        auto value = DecodePgraphPackedColorVertexAttribute(bytes);
        std::swap(value.components[0], value.components[2]);
        return value;
    }
    if(fetch.type == 6u && fetch.componentCount == 1u)
    {
        return { DecodePackedNormal(ReadVertexAttributeWord(bytes, 0)) };
    }
    return DecodePgraphPackedColorVertexAttribute(bytes);
}

PgraphVertexProgramInput BuildPgraphVertexProgramInput(
    const PgraphVertexAttributeValues& attributeValues,
    std::uint32_t suppliedAttributeMask) noexcept
{
    PgraphVertexProgramInput input{};
    for(std::uint32_t attribute = 0;
        attribute < PgraphVertexAttributeCount; ++attribute)
    {
        const std::uint32_t inputOffset =
            attribute * PgraphVertexAttributeComponentCount;
        input[inputOffset + 3] = 1.0f;
        if((suppliedAttributeMask & (1u << attribute)) == 0)
        {
            continue;
        }

        for(std::uint32_t component = 0;
            component < PgraphVertexAttributeComponentCount; ++component)
        {
            input[inputOffset + component] =
                attributeValues[attribute].components[component];
        }
    }
    return input;
}

PgraphFixedFunctionVertexInput BuildPgraphFixedFunctionVertexInput(
    const PgraphVertexAttributeValues& attributeValues,
    const PgraphVertexFetchPlan& fetchPlan,
    std::uint32_t suppliedAttributeMask) noexcept
{
    PgraphFixedFunctionVertexInput input{};
    if((suppliedAttributeMask &
        (1u << PgraphVertexPositionAttribute)) != 0)
    {
        input.position =
            attributeValues[PgraphVertexPositionAttribute].components;
    }

    if((suppliedAttributeMask &
        (1u << PgraphVertexDiffuseAttribute)) != 0)
    {
        const PgraphVertexAttributeValue& diffuse =
            attributeValues[PgraphVertexDiffuseAttribute];
        if(fetchPlan.attributes[PgraphVertexDiffuseAttribute].type == 2u)
        {
            const std::uint32_t red =
                PackPgraphFloatColorComponent(diffuse.components[0]);
            const std::uint32_t green =
                PackPgraphFloatColorComponent(diffuse.components[1]);
            const std::uint32_t blue =
                PackPgraphFloatColorComponent(diffuse.components[2]);
            const std::uint32_t alpha =
                PackPgraphFloatColorComponent(diffuse.components[3]);
            input.diffuseColor =
                (alpha << 24u) | (red << 16u) |
                (green << 8u) | blue;
        }
        else
        {
            input.diffuseColor = diffuse.packedColor;
        }
    }

    for(std::uint32_t stage = 0;
        stage < PgraphFixedFunctionTextureCount; ++stage)
    {
        const std::uint32_t attribute =
            PgraphVertexTexcoord0Attribute + stage;
        if((suppliedAttributeMask & (1u << attribute)) != 0)
        {
            input.textureCoordinates[stage] =
                attributeValues[attribute].components;
        }
    }
    return input;
}

} // namespace cxbx::nv2a
