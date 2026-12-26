#pragma once

#include "core/apu_mixer.h"

namespace cxbx::audio
{
void StartApuOutput();
void SetVoicePage(unsigned page, unsigned physical);
void PlayBuffer(unsigned index, const VoiceBuffer& voice);
void StopBuffer(unsigned index);
void SetBufferVolume(unsigned index, unsigned volume);
} // namespace cxbx::audio
