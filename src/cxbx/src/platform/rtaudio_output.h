#pragma once

#include "core/audio_mixer.h"

namespace cxbx::audio
{
// Both sources run on the same producer. The timestamp is the end of the
// block in 100 ns units on the device's PCM timeline.
using OutputSource = void (*)(MixBlock&, std::uint64_t);
bool StartAudioOutput(OutputSource voices, OutputSource apu = nullptr) noexcept;
std::uint64_t PlaybackTicks() noexcept;
} // namespace cxbx::audio
