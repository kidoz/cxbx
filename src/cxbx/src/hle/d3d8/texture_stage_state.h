// A draw reasserts the guest's deferred texture words in stage order.
#pragma once

#include <cstdint>
#include <span>

namespace cxbx::d3d8
{
enum class TextureStateTarget : std::uint8_t
{
    Mirror,
    Sampler,
    Combiner
};

struct TextureStageUpdate
{
    std::uint8_t stage;
    std::uint8_t state;
    TextureStateTarget target;
    std::uint8_t slot;
    std::uint32_t value;
};
} // namespace cxbx::d3d8
