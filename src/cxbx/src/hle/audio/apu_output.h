#pragma once

#include "core/apu_mixer.h"
#include <optional>

namespace cxbx::audio
{
void StartApuOutput();
void SetVoicePage(unsigned page, unsigned physical);
void PlayBuffer(unsigned index, const VoiceBuffer& voice);
void StopBuffer(unsigned index);
void SetBufferVolume(unsigned index, unsigned volume);
void PauseBuffer(unsigned index, bool paused);
bool TakeBufferCompletion(unsigned& voice);
std::optional<std::uint32_t> LoopBufferPosition(unsigned index);

// VP stream segment lists alternate between two banks per voice.
void SetStreamDescriptor(unsigned index, bool length, unsigned value);
void SetStreamList(unsigned voice, unsigned bank, unsigned value);
bool TakeStreamCompletion(unsigned& voice, unsigned& bank);
} // namespace cxbx::audio
