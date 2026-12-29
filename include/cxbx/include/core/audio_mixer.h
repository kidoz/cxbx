#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace cxbx::audio
{
inline constexpr unsigned OutputRate = 48000;
inline constexpr unsigned BlockFrames = 480;
using MixBlock = std::array<float, BlockFrames * 2>;

// Source-to-speaker levels in hundredths of a decibel.
struct StereoLevels
{
    int left = 0, right = 0;
    int leftToRight = -10000, rightToLeft = -10000;
    bool operator==(const StereoLevels&) const = default;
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
    float leftToRight = 0;
    float rightToLeft = 0;

    bool Valid() const noexcept;
    void SetGain(int volume, int pan) noexcept;
    void SetLevels(StereoLevels levels) noexcept;
    // For loops the span ends at the loop boundary. The prefix before
    // loopStartFrame plays once, even when resampling across the seam.
    void Mix(std::span<const std::uint8_t> pcm, bool looping, MixBlock& output,
             std::uint32_t loopStartFrame = 0) noexcept;
};
} // namespace cxbx::audio
