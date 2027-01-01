# XACT 5849 HLE support

[Reference](README.md)

This page describes implemented XACT 5849 objects, validation, ownership, and
playback limits. For the reasoning behind the implementation boundary, see
[XACT HLE design](../explanation/xact-hle.md).

## Engine and object ownership

XACT objects are emulator-owned objects with stable guest-visible handles.
The engine lifecycle includes reference counting, parameter validation,
deterministic teardown, and integration with the existing DirectSound device.

Wave banks, sound banks and 2D sound sources hold engine references. The
engine stays alive until its last reference is released.

## 2D sound sources

`CreateSoundSource` accepts `XACT_FLAG_SOUNDSOURCE_2D`. The source copies
mix-bin assignments and volume changes into its DirectSound voice settings.
The emulator applies the resulting volume and pan to new and active
cues. A cue and its source must belong to the same engine.

`SetPitch` accepts values from −8192 through 8191. It applies the absolute
pitch to new and active cues. Until the first call, playback uses the wave's
original sample rate. The host frequency is limited to 100 kHz. `xact_pitch`
verifies the absolute 48 kHz reference acoustically: a 22.05 kHz, 1000 Hz PCM
cue measures 2176.9 Hz at neutral pitch, 4353.7 Hz at +4096 and 1088.4 Hz at
−4096.

`StopSoundCues` stops the cues attached to that source. The last source
release also stops its remaining cues. `SetMasterVolume` applies to the
whole engine when the category is `XACT_CATEGORY_INDEX_UNUSED`.

## Parameter controls

`SetParameterControl` validates the descriptor, scope, flags and normalized
start and end values. A cue entry requires a live cue on the same engine and
an unused category. Global entries ignore the reserved bank pointer. Unknown
names succeed without changing playback.

For a version 11 bank with one sound, one track and a single volume mapping,
the emulator interpolates two to four points over the normalized input
range. A global control updates matching loaded banks and their cues. New
cues inherit the bank's current value and remaining steps. A cue control
affects only its target.

An immediate request applies the starting value on submission. A deferred
request applies it on the next `XACTEngineDoWork`. Each subsequent call
advances one step. The resulting gain combines with master volume and the
source's mix-bin settings. The `xact_cue` fixture uses a control named
`Gain`. Host tests check the intermediate volume values and invalid curves.

## In-memory wave banks

Registered wave banks retain the guest buffer as borrowed data until explicit
unregistration. Registration validates the version 3 bank header, segment
bounds, metadata dimensions, entry formats, and wave-data regions before
publishing an emulator-owned handle.

## Sound-bank metadata

Sound-bank creation validates the version 11 header, declared size, cue table,
and every available friendly-name string before publishing an emulator-owned
handle. Friendly-name lookup is exact and case-sensitive, returns the cue-table
index, and leaves the output at `0xFFFFFFFF` when no cue matches.

## Cue playback and lifetime

`PrepareEx`, `PlayEx`, and `Stop` resolve a one-track direct-play cue to a
registered in-memory wave bank. PCM data goes directly into an emulator-owned
DirectSound buffer. For Xbox ADPCM, the decoder converts complete blocks of
36 bytes per channel into 64 frames of 16-bit PCM. Playback rejects partial
blocks and supports mono or stereo ADPCM. Prepared and playing cue instances are owned
by their sound bank. `Stop` can release one instance, every instance for a cue
index, or every instance in the bank; final sound-bank release also destroys
all remaining voices. `XACTEngineDoWork` detects naturally completed voices and
reaps autorelease cue instances.

## Stop notifications

Stop notifications support persistent and one-shot registrations filtered by
sound bank/cue index or cue instance. Natural completion and explicit stop both
queue notifications; autoreleased notifications carry the cue-destroyed flag.
The engine honors its notification queue limit and supports polling, flushing,
and unregistering.

## Unsupported behavior

- Compact and streaming wave banks.
- Multichannel ADPCM beyond stereo, WMA entries and WMA playlists.
- Multi-track and variation sounds.
- 3D sound sources, category-specific volume, multiple mappings and
  parameter targets other than volume.
- Notification types other than stop, wave-bank notification filters, and
  event-backed notification delivery.
