// SPDX-License-Identifier: MIT
#pragma once
#include "core/audio_mixer.h"

namespace cxbx::audio
{
// Both sources run on the producer. The timestamp is the end of the block
// in 100 ns units on the 48 kHz source timeline.
using OutputSource = void (*)(MixBlock&, std::uint64_t);
void InitializeAudioOutput() noexcept;
void ShutdownAudioOutput() noexcept;
bool StartAudioOutput(OutputSource voices, OutputSource apu = nullptr) noexcept;
bool HasAudioMixer() noexcept;
std::uint64_t PlaybackTicks() noexcept;
} // namespace cxbx::audio
