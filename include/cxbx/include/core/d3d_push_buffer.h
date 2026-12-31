#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>

#include "hw/nv2a_pgraph_transform_state.h"

namespace cxbx::d3d
{

constexpr std::uint32_t PushBufferCpuCopy = 0x80000000u;
constexpr std::uint32_t PushBufferMaxBytes = 16u * 1024u * 1024u;

// Only the active run is supplied. Each record patches bytes in a private
// replay copy. Discard that copy if the run has no final terminator.
inline bool ApplyPushBufferFixups(std::span<std::byte> commands,
                                  std::span<const std::byte> run) noexcept
{
    constexpr auto word = sizeof(std::uint32_t);
    while(run.size() >= word)
    {
        std::uint32_t count;
        std::memcpy(&count, run.data(), word);
        if(count == UINT32_MAX)
        {
            return run.size() == word;
        }
        if(run.size() < 2 * word || count % word || count > run.size() - 2 * word)
        {
            return false;
        }
        std::uint32_t offset;
        std::memcpy(&offset, run.data() + word, word);
        if(offset % word || offset > commands.size() || count > commands.size() - offset)
        {
            return false;
        }
        if(count)
        {
            std::memcpy(commands.data() + offset, run.data() + 2 * word, count);
        }
        run = run.subspan(2 * word + count);
    }
    return false;
}

// Inline constant uploads reserve a load index and one or more complete
// vectors together. Only consume that packet form from HLE scratch space.
template <typename Word, typename Write>
void ApplyInlineTransformConstants(std::span<const Word> words, Write&& write)
{
    using Method = nv2a::PgraphTransformMethod;
    constexpr auto load = (1u << 18) | Method::SetTransformConstantLoad;
    while(words.size() >= 3 && words[0] == load)
    {
        const auto first = words[1];
        const auto count = words[2] >> 18;
        if((words[2] & 0x3FFFFu) != Method::SetTransformConstant0 ||
           !count || count > nv2a::TransformUploadMethodCount || count % 4 ||
           count > words.size() - 3 || first > nv2a::PgraphTransformConstantCount - count / 4)
            return;
        words = words.subspan(3);
        for(unsigned i = 0; i < count; i += 4)
        {
            std::array<float, 4> value;
            for(unsigned lane = 0; lane < 4; ++lane)
                value[lane] = std::bit_cast<float>(words[i + lane]);
            write(first + i / 4, value);
        }
        words = words.subspan(count);
    }
}

// Walk an arbitrary push packet span (inline BeginState/EndState or native
// ring bytes) and apply SET_TRANSFORM_CONSTANT uploads. Non-constant methods
// and control packets reset the open constant load cursor.
template <typename Word, typename Write>
void ApplyPushStreamTransformConstants(std::span<const Word> words, Write&& write)
{
    using Method = nv2a::PgraphTransformMethod;
    constexpr std::uint32_t invalidCursor =
        nv2a::PgraphTransformConstantComponentCount;
    constexpr std::uint32_t uploadBase = Method::SetTransformConstant0;
    constexpr std::uint32_t uploadEnd =
        uploadBase + 4u * nv2a::TransformUploadMethodCount;
    std::uint32_t componentCursor = invalidCursor;

    std::size_t i = 0;
    while(i < words.size())
    {
        const std::uint32_t header = static_cast<std::uint32_t>(words[i]);
        if(header == 0x00020000u)
        {
            componentCursor = invalidCursor;
            i += 1;
            continue;
        }
        if((header & 3u) != 0 || (header & 0x20000000u) != 0)
            return;

        const std::uint32_t count = (header >> 18) & 0x7FFu;
        if(count == 0 || count > words.size() - i - 1)
            return;
        const std::uint32_t method = header & 0x1FFFu;

        if(method == Method::SetTransformConstantLoad && count == 1)
        {
            componentCursor =
                words[i + 1] < nv2a::PgraphTransformConstantCount
                    ? static_cast<std::uint32_t>(words[i + 1]) * 4u
                    : invalidCursor;
        }
        else if(method >= uploadBase && method < uploadEnd &&
                (method - uploadBase) % 4u == 0u)
        {
            const std::uint32_t methodOffset = (method - uploadBase) / 4u;
            if(componentCursor < invalidCursor && count % 4u == 0u &&
               methodOffset <= invalidCursor - componentCursor &&
               count <= invalidCursor - componentCursor - methodOffset)
            {
                for(std::uint32_t d = 0; d < count; d += 4)
                {
                    const std::uint32_t component =
                        componentCursor + d + methodOffset;
                    std::array<float, 4> value;
                    for(unsigned lane = 0; lane < 4; ++lane)
                        value[lane] = std::bit_cast<float>(
                            static_cast<std::uint32_t>(words[i + 1 + d + lane]));
                    write(component / 4u, value);
                }
                componentCursor += count;
            }
            else
            {
                componentCursor = invalidCursor;
            }
        }
        else
        {
            componentCursor = invalidCursor;
        }
        i += count + 1u;
    }
}

inline constexpr std::array<std::uint32_t, 2> DecodeArrayElement16(
    std::uint32_t packedIndices) noexcept
{
    return { packedIndices & 0xFFFFu, packedIndices >> 16 };
}

enum class PushBufferReplay
{
    Empty,
    RecordedOnly,
    GuestDecode,
    Decode,
    Invalid,
};

enum class IndexedBatchTopology
{
    Invalid,
    PointList,
    LineList,
    LineStrip,
    TriangleList,
    TriangleStrip,
    TriangleFan,
    QuadList,
};

constexpr std::uint32_t XboxD3dResourceTypeMask = 0x00070000u;

struct RecordedTextureDescriptor
{
    std::uint32_t resourceType = 0;
    std::uint32_t dataAddress = 0;
    std::uint32_t format = 0;
    std::uint32_t size = 0;
    bool valid = false;
};

inline constexpr RecordedTextureDescriptor CaptureRecordedTextureDescriptor(
    std::uint32_t common, std::uint32_t data, std::uint32_t format,
    std::uint32_t size) noexcept
{
    return {
        common & XboxD3dResourceTypeMask,
        data,
        format,
        size,
        true,
    };
}

struct RecordedTextureDimensions
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

inline constexpr bool IsRecordedLinearTextureFormat(
    std::uint32_t format) noexcept
{
    switch(format)
    {
        case 0x11u: // LIN_R5G6B5
        case 0x12u: // LIN_A8R8G8B8
        case 0x13u: // LIN_L8
        case 0x17u: // LIN_G8B8
        case 0x1Cu: // LIN_X1R5G5B5
        case 0x1Du: // LIN_A4R4G4B4
        case 0x1Eu: // LIN_X8R8G8B8
        case 0x20u: // LIN_A8L8
        case 0x2Eu: // LIN_D24S8
        case 0x30u: // LIN_D16
            return true;
        default:
            return false;
    }
}

// A transient header with no backing may reuse its existing blank level.
// Unlike deferred uploads this requires exactly the same layout, including pitch.
inline constexpr bool CanReuseUnbackedLinearTexture(
    const RecordedTextureDescriptor& previous,
    const RecordedTextureDescriptor& current) noexcept
{
    return previous.valid && current.valid &&
           previous.resourceType == current.resourceType &&
           previous.dataAddress == 0 && current.dataAddress == 0 &&
           previous.format == current.format && previous.size == current.size &&
           IsRecordedLinearTextureFormat((current.format >> 8) & 0xFFu);
}

inline constexpr RecordedTextureDimensions DecodeRecordedTextureDimensions(
    const RecordedTextureDescriptor& descriptor) noexcept
{
    constexpr std::uint32_t formatMask = 0x0000FF00u;
    constexpr std::uint32_t formatShift = 8;
    const std::uint32_t format =
        (descriptor.format & formatMask) >> formatShift;
    if(IsRecordedLinearTextureFormat(format))
    {
        return {
            (descriptor.size & 0x00000FFFu) + 1,
            ((descriptor.size & 0x00FFF000u) >> 12) + 1,
        };
    }
    return {
        1u << ((descriptor.format & 0x00F00000u) >> 20),
        1u << ((descriptor.format & 0x0F000000u) >> 24),
    };
}

// A title can construct a linear texture by copying a surface's Data word.
// Require a full-size, tightly pitched view of this particular backbuffer.
inline constexpr bool IsBackbufferTexture(const RecordedTextureDescriptor& texture,
                                          std::uint32_t address, std::uint32_t width,
                                          std::uint32_t height) noexcept
{
    const auto format = (texture.format >> 8) & 0xFFu;
    const auto dimensions = DecodeRecordedTextureDimensions(texture);
    const auto pitch = ((texture.size >> 24) + 1u) * 64u;
    return texture.valid && texture.resourceType == 0x00040000u &&
           address != 0 && texture.dataAddress == address &&
           (texture.format & 0xF4u) == 0x20u && (format == 0x12u || format == 0x1Eu) &&
           dimensions.width == width && dimensions.height == height && pitch == width * 4u;
}

inline constexpr bool CanRefreshRecordedTexture(
    const RecordedTextureDescriptor& recorded,
    const RecordedTextureDescriptor& current) noexcept
{
    // Data is the mutable guest backing address. A late upload may move it
    // without changing the texture object recorded by the push buffer.
    if(!recorded.valid || !current.valid ||
       recorded.resourceType != current.resourceType)
    {
        return false;
    }
    if(recorded.format == current.format && recorded.size == current.size)
    {
        return true;
    }

    // Titles can recycle the guest header while an earlier push buffer still
    // owns the original texture. A collapse to a 1x1/2x2 resource is a new
    // generation, not a late backing update for the recorded texture.
    const RecordedTextureDimensions recordedDimensions =
        DecodeRecordedTextureDimensions(recorded);
    const RecordedTextureDimensions currentDimensions =
        DecodeRecordedTextureDimensions(current);
    return currentDimensions.width > 2 || currentDimensions.height > 2 ||
           (recordedDimensions.width <= 2 && recordedDimensions.height <= 2);
}

struct IndexedBatch
{
    IndexedBatchTopology topology = IndexedBatchTopology::Invalid;
    std::uint32_t primitiveCount = 0;
};

inline constexpr IndexedBatch ClassifyIndexedBatch(std::uint32_t beginEndOperation,
                                                   std::uint32_t indexCount) noexcept
{
    switch(beginEndOperation)
    {
        case 1:
            return { indexCount == 0 ? IndexedBatchTopology::Invalid
                                     : IndexedBatchTopology::PointList,
                     indexCount };
        case 2:
            return { indexCount < 2 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::LineList,
                     indexCount / 2 };
        case 4:
            return { indexCount < 2 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::LineStrip,
                     indexCount < 2 ? 0 : indexCount - 1 };
        case 5:
            return { indexCount < 3 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::TriangleList,
                     indexCount / 3 };
        case 6:
            return { indexCount < 3 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::TriangleStrip,
                     indexCount < 3 ? 0 : indexCount - 2 };
        case 7:
            return { indexCount < 3 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::TriangleFan,
                     indexCount < 3 ? 0 : indexCount - 2 };
        case 8:
            return { indexCount < 4 ? IndexedBatchTopology::Invalid
                                    : IndexedBatchTopology::QuadList,
                     indexCount / 4 };
        default:
            return {};
    }
}

inline PushBufferReplay ClassifyPushBuffer(std::uint32_t common, std::uint32_t dataAddress,
                                           std::uint32_t size,
                                           std::uint32_t allocationSize) noexcept
{
    if(size == 0)
    {
        return PushBufferReplay::Empty;
    }
    if(size > PushBufferMaxBytes || size > allocationSize ||
       (size % sizeof(std::uint32_t)) != 0)
    {
        return PushBufferReplay::Invalid;
    }
    // A non-CPU-copy push buffer stores an Xbox GPU address in Data, not a host
    // pointer. It must be resolved through guest physical memory before decode.
    if((common & PushBufferCpuCopy) == 0)
    {
        return dataAddress == 0 ? PushBufferReplay::RecordedOnly
                                : PushBufferReplay::GuestDecode;
    }
    if(dataAddress == 0)
    {
        return PushBufferReplay::Invalid;
    }
    return PushBufferReplay::Decode;
}

inline PushBufferReplay SelectPushBufferReplay(bool hasRegisteredData,
                                               bool hasRecordedDraws,
                                               std::uint32_t common,
                                               std::uint32_t dataAddress,
                                               std::uint32_t size,
                                               std::uint32_t allocationSize) noexcept
{
    if(hasRegisteredData)
    {
        return PushBufferReplay::Decode;
    }
    if(hasRecordedDraws)
    {
        return PushBufferReplay::RecordedOnly;
    }
    return ClassifyPushBuffer(common, dataAddress, size, allocationSize);
}

template <typename ReadWord, typename HandleMethod>
bool WalkPushBuffer(std::uint32_t size, ReadWord&& readWord,
                    HandleMethod&& handleMethod)
{
    if(size < sizeof(std::uint32_t) || size > PushBufferMaxBytes ||
       (size % sizeof(std::uint32_t)) != 0)
    {
        return false;
    }

    std::uint32_t offset = 0;
    std::uint32_t guard = 0;
    std::uint32_t returnOffset = 0;
    const std::uint32_t guardLimit = (size / sizeof(std::uint32_t)) * 2;
    bool inSubroutine = false;

    while(offset <= size - sizeof(std::uint32_t) && guard++ < guardLimit)
    {
        std::uint32_t word = 0;
        if(!readWord(offset, word))
        {
            return false;
        }
        offset += sizeof(std::uint32_t);

        if((word & 0xE0000003u) == 0x20000000u || (word & 3u) == 1u)
        {
            const std::uint32_t target =
                word & ((word & 0xE0000003u) == 0x20000000u ? 0x1FFFFFFCu
                                                            : 0xFFFFFFFCu);
            if(target >= size)
            {
                return false;
            }
            offset = target;
            continue;
        }

        if((word & 3u) == 2u)
        {
            const std::uint32_t target = word & 0xFFFFFFFCu;
            if(inSubroutine || target >= size)
            {
                return false;
            }
            returnOffset = offset;
            inSubroutine = true;
            offset = target;
            continue;
        }

        if(word == 0x00020000u)
        {
            if(!inSubroutine)
            {
                return false;
            }
            offset = returnOffset;
            inSubroutine = false;
            continue;
        }

        if((word & 0xE0030003u) != 0 && (word & 0xE0030003u) != 0x40000000u)
        {
            return false;
        }

        const bool incrementing = (word & 0xE0030003u) == 0;
        std::uint32_t method = word & 0x1FFCu;
        const std::uint32_t subchannel = (word >> 13) & 0x07u;
        const std::uint32_t count = (word >> 18) & 0x07FFu;
        if(count > (size - offset) / sizeof(std::uint32_t))
        {
            return false;
        }

        for(std::uint32_t index = 0; index < count; ++index)
        {
            std::uint32_t data = 0;
            if(!readWord(offset, data) || !handleMethod(subchannel, method, data))
            {
                return false;
            }
            offset += sizeof(std::uint32_t);
            if(incrementing)
            {
                method += sizeof(std::uint32_t);
            }
        }
    }

    return offset == size && !inSubroutine;
}

template <typename ReadWord>
bool ValidatePushBuffer(std::uint32_t size, ReadWord&& readWord)
{
    return WalkPushBuffer(
        size, readWord,
        [](std::uint32_t, std::uint32_t, std::uint32_t)
        { return true; });
}

} // namespace cxbx::d3d
