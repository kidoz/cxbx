// A draw reasserts the guest's deferred texture words in stage order.
#pragma once

#include <cstdint>
#include <span>

namespace cxbx::d3d8
{
// The guest reference range is independent of the host depth attachment.
enum class ShadowDepth : std::uint8_t
{
    // Values are packed into the fragment shader's stage constants.
    Normalized = 0,
    D16 = 1,
    D24 = 2
};

struct ShadowSampling
{
    ShadowDepth depth = ShadowDepth::Normalized;
    bool texelCoordinates = false;
};

enum class TextureStateTarget : std::uint8_t
{
    Mirror,
    Sampler,
    Combiner
};

// Levels after the base image. Each starts at its own row or DXT block
// pitch in the base format and is borrowed only for the bind.
struct TextureMip
{
    const void* pixels;
    unsigned int pitch;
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
