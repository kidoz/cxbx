// A DirectSound device that plays nothing, for a host with no usable audio
// endpoint. It is what the HLE drives of a host device -- IDirectSound8 and,
// through it, IDirectSoundBuffer and IDirectSoundNotify -- over a
// cxbx::audio::NullAudioBuffer, so that a title runs its audio logic
// unchanged and only the sound is missing.
//
// Included inside namespace XTL, after dsound_emulation.h, which brings the
// host DirectSound interfaces in there.

#pragma once

// A device with its creation reference, as DirectSoundCreate8 hands out.
// Null when the memory cannot be had.
IDirectSound8* CreateNullHostDevice() noexcept;
