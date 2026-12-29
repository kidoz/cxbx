// Shared buffer storage, cursor and notification model. Buffers can run
// silently on the steady clock or publish PCM to the output mixer.

#ifndef CXBX_CORE_NULL_AUDIO_H
#define CXBX_CORE_NULL_AUDIO_H

#include "core/audio_mixer.h"
#include <cstdint>
#include <memory>

namespace cxbx::audio
{
struct NullAudioState;

// DSBLOCK_*.
enum NullAudioLock : std::uint32_t
{
    NullAudioLockFromWriteCursor = 0x00000001,
    NullAudioLockEntireBuffer = 0x00000002
};

// DSBPN_OFFSETSTOP, the notification that fires when the buffer stops: at
// the end of a non-looping buffer, or on Stop.
inline constexpr std::uint32_t kNullAudioNotifyStop = 0xFFFFFFFFu;

// Upper bound on notification positions a buffer accepts. DirectSound titles
// use a handful; the cap keeps guest-controlled counts bounded.
inline constexpr std::uint32_t kNullAudioMaxNotifications = 1024;

// Signalling runs under the buffer lock. Implementations must not re-enter
// the buffer. A notification retains its event until removed or replaced.
struct AudioEvent
{
    virtual ~AudioEvent() = default;
    virtual void Signal() noexcept = 0;
};

struct NullAudioNotification
{
    std::uint32_t position = 0;
    std::shared_ptr<AudioEvent> event;
};

// Time in hundred-nanosecond units. Tests can supply a deterministic clock.
using NullAudioClock = std::uint64_t (*)();

class NullAudioBuffer final
{
  public:
    // `bytes` of memory, played at `bytesPerSecond`; the cursor stays on
    // `blockAlign` boundaries, within the whole frames. Null when there is
    // less than one frame, nothing to play, no frame, or the memory cannot
    // be had.
    [[nodiscard]] static std::unique_ptr<NullAudioBuffer> Create(
        std::uint32_t bytes, std::uint32_t bytesPerSecond,
        std::uint32_t blockAlign) noexcept;

    NullAudioBuffer(const NullAudioBuffer&) = delete;
    NullAudioBuffer& operator=(const NullAudioBuffer&) = delete;
    ~NullAudioBuffer();

    [[nodiscard]] std::uint32_t Bytes() const noexcept;

    // Called before publishing the buffer to its owner. Only Commit copies
    // from guest-writable lock memory into the mixer's private snapshot.
    bool EnableMixing(PcmVoice voice, NullAudioClock playbackClock) noexcept;
    bool Commit(const void* first, std::uint32_t firstBytes, const void* second,
                std::uint32_t secondBytes) noexcept;
    void SetGain(int volume, int pan) noexcept;
    static void MixAll(MixBlock& output, std::uint64_t endTicks) noexcept;

    // IDirectSoundBuffer::Lock: the bytes from `offset`, in two parts when
    // the region wraps. From the write cursor, or the whole buffer, by the
    // flags. False when the region does not fit the buffer; the parts are
    // then left alone.
    [[nodiscard]] bool Lock(std::uint32_t offset, std::uint32_t bytes,
                            std::uint32_t flags, std::uint8_t*& first,
                            std::uint32_t& firstBytes, std::uint8_t*& second,
                            std::uint32_t& secondBytes) noexcept;

    // IDirectSoundBuffer::Play, from where the cursor is. A buffer that is
    // already playing goes on, taking the new `looping`. One that ran to its
    // end starts over when it is to loop, and stays finished otherwise.
    void Play(bool looping) noexcept;

    // Byte offsets within the play region. Zero length extends to its end.
    [[nodiscard]] bool SetLoopRegion(std::uint32_t start, std::uint32_t length) noexcept;

    // IDirectSoundBuffer::Stop: the cursor stays where it is, a later Play
    // goes on from there, and the stop notification fires.
    void Stop() noexcept;

    // IDirectSoundBuffer::SetCurrentPosition. False past the end of the
    // buffer.
    [[nodiscard]] bool SetPosition(std::uint32_t position) noexcept;

    // IDirectSoundBuffer::GetCurrentPosition. The write cursor runs a
    // little ahead of the play cursor while the buffer plays.
    void GetPosition(std::uint32_t& play, std::uint32_t& write) const noexcept;

    [[nodiscard]] bool IsPlaying() const noexcept;

    // IDirectSoundBuffer::SetFrequency: the cursor advances at the format's
    // rate, scaled by `frequency`.
    void SetFrequency(std::uint32_t frequency, std::uint32_t formatRate) noexcept;

    // IDirectSoundNotify::SetNotificationPositions: none when `count` is
    // zero. Failure preserves the previous registrations.
    [[nodiscard]] bool SetNotifications(const NullAudioNotification* notifications,
                                        std::uint32_t count);

    // Fires the notifications whose position the cursor has passed since
    // the last poll. A timer polls every buffer that has notifications
    // every few milliseconds.
    void Poll() noexcept;
    static void PollAll() noexcept;

    static void SetClock(NullAudioClock clock) noexcept;

    // Off in a test, which polls by hand.
    static void SetNotificationTimerEnabled(bool enabled) noexcept;

  private:
    explicit NullAudioBuffer(std::unique_ptr<NullAudioState> state) noexcept;

    std::unique_ptr<NullAudioState> state_;
};
} // namespace cxbx::audio

#endif // CXBX_CORE_NULL_AUDIO_H
