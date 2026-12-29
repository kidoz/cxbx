#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>

namespace cxbx::audio
{
inline constexpr unsigned OutputRate = 48000;
inline constexpr unsigned BlockFrames = 480;
using MixBlock = std::array<float, BlockFrames * 2>;

// One producer (the mixer), one consumer (the device callback). A partial
// read keeps the current block reserved until its last frame is copied.
class AudioQueue
{
  public:
    [[nodiscard]] bool Full() const noexcept;
    [[nodiscard]] bool Push(const MixBlock& block) noexcept;
    unsigned Read(float* output, unsigned frames) noexcept;

  private:
    std::array<MixBlock, 2> blocks{};
    std::atomic<unsigned> written{};
    std::atomic<unsigned> read{};
    unsigned offset = 0;
};

// One phase unit is 1/OutputRate of a source frame. Keeping the remainder
// across render calls avoids drift at fractional ratios such as 44100/48000.
struct PcmVoice
{
    unsigned channels = 0;
    unsigned bits = 0;
    unsigned frequency = 0;
    std::uint64_t phase = 0;
    float left = 1;
    float right = 1;

    bool Valid() const noexcept;
    void SetGain(int volume, int pan) noexcept;
    // For loops the span ends at the loop boundary. The prefix before
    // loopStartFrame plays once, even when resampling across the seam.
    void Mix(std::span<const std::uint8_t> pcm, bool looping, MixBlock& output,
             std::uint32_t loopStartFrame = 0) noexcept;
};
} // namespace cxbx::audio
