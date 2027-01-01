#include "dsp_effect_image.h"

#include <array>
#include <cstring>
#include <limits>
#include <new>

namespace cxbx::audio
{
namespace
{
constexpr std::size_t ImageHeaderSize = 0x818;
constexpr std::size_t EffectMapSize = 32;
constexpr std::size_t EffectDescriptorBaseSize = 40;

std::uint32_t ReadU32(const std::uint8_t* data)
{
    std::uint32_t value = 0;
    std::memcpy(&value, data, sizeof(value));
    return value;
}

void WriteU32(std::uint8_t* output, std::uint32_t value)
{
    std::memcpy(output, &value, sizeof(value));
}

bool ValidRange(std::size_t offset, std::size_t length, std::size_t size)
{
    return offset <= size && length <= size - offset;
}

class DspLfsr
{
public:
    std::array<std::uint8_t, 8> Step(std::uint32_t low = 0, std::uint32_t high = 0)
    {
        if(low == 0 && high == 0)
        {
            low = low_;
            high = high_;
        }

        std::uint32_t esi = (high << 2) | (low >> 30);
        std::uint32_t edx = (low << 2) ^ low;
        esi ^= high;
        esi = (esi << 1) | (edx >> 31);
        edx = (edx << 1) ^ low;
        edx = (edx << 28) ^ high;
        const std::uint32_t ecx = (low >> 1) | (high << 31);
        esi ^= ecx;
        edx &= 0x80000000U;
        edx |= high >> 1;
        low_ = esi;
        high_ = edx;

        std::array<std::uint8_t, 8> bytes{};
        WriteU32(bytes.data(), low_);
        WriteU32(bytes.data() + 4, high_);
        return bytes;
    }

private:
    std::uint32_t low_ = 0;
    std::uint32_t high_ = 0;
};

std::array<std::uint8_t, 8> GenerateKey(DspLfsr& lfsr)
{
    lfsr.Step(0x49DE12BAU, 0x7FA49BCAU);
    std::array<std::uint8_t, 8> key{};
    for(unsigned index = 0; index < 80; ++index)
    {
        key = lfsr.Step();
    }
    return key;
}

bool DecodeInPlace(std::vector<std::uint8_t>& image, std::size_t offset, std::size_t size)
{
    if(size == 0)
    {
        return true;
    }
    if(!ValidRange(offset, size, image.size()) || !ValidRange(offset, 8, image.size()))
    {
        return false;
    }

    std::array<std::uint8_t, 8> block{};
    std::memcpy(block.data(), image.data() + offset, block.size());
    DspLfsr lfsr;
    auto key = GenerateKey(lfsr);
    key = lfsr.Step();
    for(std::size_t index = 0; index < size; ++index)
    {
        const std::size_t lane = index & 7;
        const std::uint32_t product = static_cast<std::uint32_t>(key[lane]) * block[lane];
        const std::uint32_t value = static_cast<std::uint32_t>(image[offset + index]) - product;
        const auto random = lfsr.Step();
        image[offset + index] = static_cast<std::uint8_t>(key[lane] ^ random[0] ^ (value & 0xFFU));
    }
    return true;
}

bool WritePointer(std::vector<std::uint8_t>& descriptor, std::size_t offset, const void* pointer)
{
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    if(address > std::numeric_limits<std::uint32_t>::max())
    {
        return false;
    }
    WriteU32(descriptor.data() + offset, static_cast<std::uint32_t>(address));
    return true;
}
} // namespace

std::shared_ptr<DspEffectImage> DspEffectImage::Parse(const std::uint8_t* data, std::size_t size)
{
    if(data == nullptr || size < ImageHeaderSize)
    {
        return nullptr;
    }

    try
    {
        const std::uint64_t infoOffset64 = ImageHeaderSize +
                                           (static_cast<std::uint64_t>(ReadU32(data + 0x804)) +
                                            ReadU32(data + 0x80C)) *
                                               4;
        if(infoOffset64 > size || !ValidRange(static_cast<std::size_t>(infoOffset64), 8, size))
        {
            return nullptr;
        }
        const auto infoOffset = static_cast<std::size_t>(infoOffset64);
        const std::uint32_t effectCount = ReadU32(data + infoOffset);
        if(effectCount == 0 || effectCount > (size - infoOffset - 8) / EffectMapSize ||
           effectCount > (std::numeric_limits<std::size_t>::max() - EffectDescriptorBaseSize) / EffectMapSize)
        {
            return nullptr;
        }

        const std::size_t descriptorSize = (effectCount - 1) * EffectMapSize + EffectDescriptorBaseSize;
        if(!ValidRange(infoOffset, descriptorSize, size) ||
           !ValidRange(infoOffset + descriptorSize, static_cast<std::size_t>(effectCount) * 8, size))
        {
            return nullptr;
        }

        auto result = std::shared_ptr<DspEffectImage>(new(std::nothrow) DspEffectImage);
        if(result == nullptr)
        {
            return nullptr;
        }
        result->image_.assign(data, data + size);
        result->descriptor_.assign(descriptorSize, 0);
        result->scratch_.resize(effectCount);

        if(!DecodeInPlace(result->image_, infoOffset + descriptorSize,
                          static_cast<std::size_t>(effectCount) * 8))
        {
            return nullptr;
        }

        WriteU32(result->descriptor_.data(), effectCount);
        WriteU32(result->descriptor_.data() + 4, ReadU32(data + infoOffset + 4));
        for(std::uint32_t index = 0; index < effectCount; ++index)
        {
            const std::size_t source = infoOffset + 8 + index * EffectMapSize;
            const std::uint32_t codeOffset = ReadU32(data + source);
            const std::uint32_t codeSize = ReadU32(data + source + 4);
            const std::uint32_t stateOffset = ReadU32(data + source + 8);
            const std::uint32_t stateSize = ReadU32(data + source + 12);
            const std::uint32_t yOffset = ReadU32(data + source + 16);
            const std::uint32_t ySize = ReadU32(data + source + 20);
            const std::uint32_t scratchSize = ReadU32(data + source + 28);
            if(!ValidRange(codeOffset, codeSize, size) || !ValidRange(stateOffset, stateSize, size) ||
               !ValidRange(yOffset, ySize, size) ||
               !DecodeInPlace(result->image_, codeOffset, codeSize))
            {
                return nullptr;
            }

            auto& scratch = result->scratch_[index];
            scratch.assign(scratchSize, 0);
            const std::size_t target = 8 + index * EffectMapSize;
            const void* code = codeOffset == 0 ? nullptr : result->image_.data() + codeOffset;
            const void* state = stateOffset == 0 ? nullptr : result->image_.data() + stateOffset;
            const void* yMemory = yOffset == 0 ? nullptr : result->image_.data() + yOffset;
            const void* scratchMemory = scratch.empty() ? nullptr : scratch.data();
            if(!WritePointer(result->descriptor_, target, code) ||
               !WritePointer(result->descriptor_, target + 8, state) ||
               !WritePointer(result->descriptor_, target + 16, yMemory) ||
               !WritePointer(result->descriptor_, target + 24, scratchMemory))
            {
                return nullptr;
            }
            WriteU32(result->descriptor_.data() + target + 4, codeSize);
            WriteU32(result->descriptor_.data() + target + 12, stateSize);
            WriteU32(result->descriptor_.data() + target + 20, ySize);
            WriteU32(result->descriptor_.data() + target + 28, scratchSize);
        }
        return result;
    }
    catch(const std::bad_alloc&)
    {
        return nullptr;
    }
}

void* DspEffectImage::Descriptor()
{
    return descriptor_.data();
}

bool DspEffectImage::ReadEffectData(
    std::uint32_t index, std::size_t offset, void* output, std::size_t size) const
{
    if(output == nullptr && size != 0)
    {
        return false;
    }
    const std::size_t count = ReadU32(descriptor_.data());
    if(index >= count)
    {
        return false;
    }
    const std::size_t map = 8 + index * EffectMapSize;
    const auto state = reinterpret_cast<const std::uint8_t*>(ReadU32(descriptor_.data() + map + 8));
    const std::size_t stateSize = ReadU32(descriptor_.data() + map + 12);
    if(state == nullptr || !ValidRange(offset, size, stateSize))
    {
        return false;
    }
    if(size == 0)
    {
        return true;
    }
    std::memcpy(output, state + offset, size);
    return true;
}

bool DspEffectImage::WriteEffectData(
    std::uint32_t index, std::size_t offset, const void* input, std::size_t size)
{
    if(input == nullptr && size != 0)
    {
        return false;
    }
    const std::size_t count = ReadU32(descriptor_.data());
    if(index >= count)
    {
        return false;
    }
    const std::size_t map = 8 + index * EffectMapSize;
    const auto state = reinterpret_cast<std::uint8_t*>(ReadU32(descriptor_.data() + map + 8));
    const std::size_t stateSize = ReadU32(descriptor_.data() + map + 12);
    if(state == nullptr || !ValidRange(offset, size, stateSize))
    {
        return false;
    }
    if(size == 0)
    {
        return true;
    }
    std::memcpy(state + offset, input, size);
    return true;
}
} // namespace cxbx::audio
