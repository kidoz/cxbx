// The HLE uses the same buffer and notification adapter with or without
// a working output device. A playback clock enables software mixing.
//
// Included inside namespace XTL, after dsound_emulation.h, which brings the
// host DirectSound interfaces in there.

#pragma once

IDirectSound8* CreateSoftwareHostDevice(std::uint64_t (*playbackClock)()) noexcept;
IDirectSound8* CreateNullHostDevice() noexcept;

// Xbox extension for buffers created by the software device, in PCM bytes.
HRESULT SetSoftwareLoopRegion(IDirectSoundBuffer* buffer, DWORD start, DWORD length) noexcept;
void SetSoftwareVoice(IDirectSoundBuffer* buffer, LONG volume, LONG pan, DWORD frequency,
                      cxbx::audio::StereoLevels levels) noexcept;
