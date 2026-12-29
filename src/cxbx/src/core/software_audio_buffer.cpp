#include "core/software_audio_buffer.h"

#include "core/audio_poller.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <shared_mutex>

#include <cstring>
#include <new>
#include <utility>

namespace cxbx::audio
{
struct SoftwareAudioState
{
    std::shared_mutex Lock;
    std::mutex RegistrationLock;
    std::unique_ptr<std::uint8_t[]> Memory;

    std::unique_ptr<std::uint8_t[]> Committed;
    PcmVoice Voice{};
    StereoLevels Levels{};
    bool HasLevels = false;
    AudioClock PlaybackClock = nullptr;
    SoftwareAudioState* NextMixed = nullptr;
    std::uint64_t MixedUntil = 0;

    // The memory, as it was asked for, and the whole frames in it: the
    // cursor never leaves them.
    std::uint32_t Bytes;
    std::uint32_t PlayableBytes;
    std::uint32_t LoopStart = 0;
    std::uint32_t LoopEnd;
    std::uint32_t BytesPerSecond;
    std::uint32_t BlockAlign;

    // The cursor runs at the format's rate, scaled by the frequency.
    std::uint32_t FormatRate = 0;
    std::uint32_t Frequency = 0;

    bool Playing = false;
    bool Looping = false;

    // Where the current run started, or where the buffer stopped.
    std::uint32_t Position = 0;
    std::uint64_t StartClock = 0;

    std::unique_ptr<AudioNotification[]> Notifications;
    std::uint32_t NotificationCount = 0;

    // Unwrapped byte position within the current rate/seek segment.
    std::uint64_t LastPolled = 0;
    bool WasPlaying = false;

    SoftwareAudioState(std::unique_ptr<std::uint8_t[]> memory, std::uint32_t bytes,
                       std::uint32_t bytesPerSecond, std::uint32_t blockAlign) noexcept
        : Memory(std::move(memory)), Bytes(bytes),
          PlayableBytes(bytes / blockAlign * blockAlign), LoopEnd(PlayableBytes), BytesPerSecond(bytesPerSecond),
          BlockAlign(blockAlign)
    {
    }
};

namespace
{
// Hundred-nanosecond units in a second.
constexpr std::uint64_t kTicksPerSecond = 10000000ull;

// How far ahead of the play cursor the write cursor is while the buffer
// plays: the time a mixer works ahead of what is heard. In ticks.
constexpr std::uint64_t kWriteCursorLeadTicks = 100000ull;

std::uint64_t SteadyClock() noexcept
{
    using Ticks = std::chrono::duration<std::uint64_t, std::ratio<1, kTicksPerSecond>>;
    return std::chrono::duration_cast<Ticks>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::atomic<AudioClock> g_Clock{ SteadyClock };

std::uint64_t Now(const SoftwareAudioState& state) noexcept
{
    return state.PlaybackClock ? state.PlaybackClock() : g_Clock.load()();
}

// The mixer takes this lock before the per-buffer lock. Unlinking under
// exclusive ownership ensures a render pass cannot outlive a buffer.
std::mutex g_MixLock;
SoftwareAudioState* g_Mixed = nullptr;
std::uint64_t g_MixedUntil = 0;

std::uint32_t AlignDown(std::uint64_t value, std::uint32_t alignment) noexcept
{
    return static_cast<std::uint32_t>(value / alignment * alignment);
}

// A cursor: inside the buffer, on a block boundary.
std::uint32_t Wrap(const SoftwareAudioState& state, std::uint64_t value) noexcept
{
    if(state.Looping && value >= state.LoopEnd)
    {
        value = state.LoopStart + (value - state.LoopEnd) % (state.LoopEnd - state.LoopStart);
    }
    return AlignDown(value % state.PlayableBytes, state.BlockAlign);
}

std::uint64_t ElapsedBytes(const SoftwareAudioState& state, std::uint64_t now) noexcept
{
    const std::uint64_t ticks = now > state.StartClock ? now - state.StartClock : 0;
    // By whole seconds and the rest, so that a long run does not overflow.
    std::uint64_t bytes = (ticks / kTicksPerSecond) * state.BytesPerSecond +
                          (ticks % kTicksPerSecond) * state.BytesPerSecond / kTicksPerSecond;
    if(state.FormatRate != 0 && state.Frequency != state.FormatRate)
    {
        bytes = static_cast<std::uint64_t>(
            static_cast<double>(bytes) * state.Frequency / state.FormatRate);
    }

    return bytes;
}

// Where the cursor is at `now`, and whether the buffer is playing: a buffer
// that is not playing sits where it was left, and one that ran to its end
// sits at the end.
std::uint32_t Cursor(const SoftwareAudioState& state, std::uint64_t now, bool& playing) noexcept
{
    if(!state.Playing)
    {
        playing = false;
        return state.Position;
    }

    const std::uint64_t raw = state.Position + ElapsedBytes(state, now);
    playing = state.Looping || raw < state.PlayableBytes;
    return playing ? Wrap(state, raw) : state.PlayableBytes;
}

// Leaves a buffer that ran to its end stopped at the end, and one that
// plays with its cursor in Position, so that a change counts from here.
// Whether it plays. Under the buffer's lock.
bool Settle(SoftwareAudioState& state, std::uint64_t now) noexcept
{
    bool playing = false;
    state.Position = Cursor(state, now, playing);
    if(!playing || now > state.StartClock)
    {
        state.StartClock = now;
    }
    if(!playing)
    {
        state.Playing = false;
    }

    return playing;
}

// Fires the notifications the cursor has passed since the last pass, and
// the stop notification when playback has ended or stopped. Under the
// buffer's lock.
void Pass(SoftwareAudioState& state, std::uint64_t now, bool wasPlaying) noexcept
{
    bool playing = false;
    const auto cursor = Cursor(state, now, playing);
    const auto raw = playing && state.Looping ? state.Position + ElapsedBytes(state, now) : cursor;
    const auto current = raw / state.BlockAlign * state.BlockAlign;
    if(wasPlaying)
    {
        const auto passed = current >= state.LastPolled ? current - state.LastPolled : 0;
        const auto previous = Wrap(state, state.LastPolled);
        for(std::uint32_t i = 0; i < state.NotificationCount; ++i)
        {
            const AudioNotification& notification = state.Notifications[i];
            const bool stop = notification.position == kAudioNotifyStop;
            if(stop ? playing : notification.position >= state.PlayableBytes)
            {
                continue;
            }

            if(stop)
            {
                notification.event->Signal();
                continue;
            }
            const auto end = state.Looping ? state.LoopEnd : state.PlayableBytes;
            if(notification.position >= end)
            {
                continue;
            }
            // Only offsets inside the repeated portion can be crossed again.
            if(notification.position <= previous &&
               (!state.Looping || notification.position < state.LoopStart))
            {
                continue;
            }
            const auto distance = notification.position > previous
                                      ? notification.position - previous
                                      : end - previous + (notification.position - state.LoopStart);
            if(distance <= passed)
            {
                notification.event->Signal();
            }
        }
    }

    state.LastPolled = current;
    state.WasPlaying = playing;
}

bool PollBuffer(SoftwareAudioState& state) noexcept
{
    const std::lock_guard lock(state.Lock);
    Pass(state, Now(state), state.WasPlaying);
    return true;
}

AudioPoller<SoftwareAudioState> g_Notifications(std::chrono::milliseconds(10), PollBuffer);
} // namespace

SoftwareAudioBuffer::SoftwareAudioBuffer(std::unique_ptr<SoftwareAudioState> state) noexcept
    : state_(std::move(state))
{
}

SoftwareAudioBuffer::~SoftwareAudioBuffer()
{
    if(state_->Committed)
    {
        const std::lock_guard mixLock(g_MixLock);
        auto** link = &g_Mixed;
        while(*link != state_.get())
        {
            link = &(*link)->NextMixed;
        }
        *link = state_->NextMixed;
    }

    if(state_->NotificationCount)
    {
        g_Notifications.Remove(*state_);
    }
}

std::unique_ptr<SoftwareAudioBuffer> SoftwareAudioBuffer::Create(std::uint32_t bytes,
                                                                 std::uint32_t bytesPerSecond,
                                                                 std::uint32_t blockAlign) noexcept
{
    if(blockAlign == 0 || bytes < blockAlign || bytesPerSecond == 0)
    {
        return nullptr;
    }

    std::unique_ptr<std::uint8_t[]> memory(new(std::nothrow) std::uint8_t[bytes]());
    std::unique_ptr<SoftwareAudioState> state(
        new(std::nothrow) SoftwareAudioState(std::move(memory), bytes, bytesPerSecond, blockAlign));
    if(state == nullptr || state->Memory == nullptr)
    {
        return nullptr;
    }

    return std::unique_ptr<SoftwareAudioBuffer>(new(std::nothrow) SoftwareAudioBuffer(std::move(state)));
}

std::uint32_t SoftwareAudioBuffer::Bytes() const noexcept
{
    return state_->Bytes;
}

bool SoftwareAudioBuffer::EnableMixing(PcmVoice voice, AudioClock playbackClock) noexcept
{
    auto& state = *state_;
    if(!voice.Valid() || !playbackClock || state.Committed ||
       voice.channels * (voice.bits / 8) != state.BlockAlign)
    {
        return false;
    }
    state.Committed.reset(new(std::nothrow) std::uint8_t[state.Bytes]);
    if(!state.Committed)
    {
        return false;
    }
    const int silence = voice.bits == 8 ? 128 : 0;
    std::memset(state.Memory.get(), silence, state.Bytes);
    std::memset(state.Committed.get(), silence, state.Bytes);
    state.Voice = voice;
    state.PlaybackClock = playbackClock;
    const std::lock_guard mixLock(g_MixLock);
    // Include blocks queued before this buffer was allocated. A short
    // packet must not complete while its first block is still queued.
    state.MixedUntil = g_MixedUntil;
    state.NextMixed = g_Mixed;
    g_Mixed = &state;
    return true;
}

bool SoftwareAudioBuffer::Commit(const void* first, std::uint32_t firstBytes,
                                 const void* second, std::uint32_t secondBytes) noexcept
{
    auto& state = *state_;
    if(!state.Committed)
    {
        return first != nullptr;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(state.Memory.get());
    const auto offset = reinterpret_cast<std::uintptr_t>(first) - base;
    if(!first || offset >= state.Bytes || firstBytes > state.Bytes - offset ||
       (secondBytes && (second != state.Memory.get() || secondBytes > offset)))
    {
        return false;
    }
    const std::lock_guard lock(state.Lock);
    std::memcpy(state.Committed.get() + offset, state.Memory.get() + offset, firstBytes);
    if(secondBytes)
    {
        std::memcpy(state.Committed.get(), state.Memory.get(), secondBytes);
    }
    return true;
}

void SoftwareAudioBuffer::SetGain(int volume, int pan) noexcept
{
    const std::lock_guard lock(state_->Lock);
    state_->Voice.SetGain(volume, pan);
    state_->HasLevels = false;
}

void SoftwareAudioBuffer::MixAll(MixBlock& output, std::uint64_t endTicks) noexcept
{
    const std::lock_guard mixLock(g_MixLock);
    g_MixedUntil = endTicks;
    for(auto* state = g_Mixed; state; state = state->NextMixed)
    {
        const std::lock_guard lock(state->Lock);
        state->MixedUntil = endTicks;
        if(state->Playing)
        {
            const auto end = state->Looping ? state->LoopEnd : state->PlayableBytes;
            state->Voice.Mix({ state->Committed.get(), end }, state->Looping, output,
                             state->LoopStart / state->BlockAlign);
        }
    }
}

bool SoftwareAudioBuffer::Lock(std::uint32_t offset, std::uint32_t bytes, std::uint32_t flags,
                               std::uint8_t*& first, std::uint32_t& firstBytes,
                               std::uint8_t*& second, std::uint32_t& secondBytes) noexcept
{
    SoftwareAudioState& state = *state_;
    if((flags & AudioLockEntireBuffer) != 0)
    {
        offset = 0;
        bytes = state.Bytes;
    }
    else if((flags & AudioLockFromWriteCursor) != 0)
    {
        std::uint32_t play = 0;
        GetPosition(play, offset);
    }

    if(bytes == 0 || bytes > state.Bytes || offset >= state.Bytes)
    {
        return false;
    }

    const std::uint32_t toEnd = state.Bytes - offset;
    first = state.Memory.get() + offset;
    if(bytes <= toEnd)
    {
        firstBytes = bytes;
        second = nullptr;
        secondBytes = 0;
    }
    else
    {
        firstBytes = toEnd;
        second = state.Memory.get();
        secondBytes = bytes - toEnd;
    }

    return true;
}

bool SoftwareAudioBuffer::SetLoopRegion(std::uint32_t start, std::uint32_t length) noexcept
{
    auto& state = *state_;
    if(start >= state.PlayableBytes || length > state.PlayableBytes - start ||
       start % state.BlockAlign != 0 || length % state.BlockAlign != 0)
    {
        return false;
    }
    const auto end = length ? start + length : state.PlayableBytes;
    const std::lock_guard lock(state.Lock);
    if(state.Looping && state.Playing && (state.LoopStart != start || state.LoopEnd != end))
    {
        const auto now = Now(state);
        Pass(state, now, state.WasPlaying);
        Settle(state, now);
        state.LastPolled = state.Position;
    }
    state.LoopStart = start;
    state.LoopEnd = end;
    return true;
}

void SoftwareAudioBuffer::Play(bool looping) noexcept
{
    SoftwareAudioState& state = *state_;
    const std::lock_guard lock(state.Lock);
    const std::uint64_t now = Now(state);

    Pass(state, now, state.WasPlaying);
    const bool playing = Settle(state, now);
    state.LastPolled = state.Position;
    state.Looping = looping;
    if(!playing)
    {
        state.Playing = looping || state.Position < state.PlayableBytes;
        // A newly started voice first reaches the next unmixed block.
        state.StartClock = now > state.MixedUntil ? now : state.MixedUntil;
        state.Voice.phase = static_cast<std::uint64_t>(state.Position / state.BlockAlign) * OutputRate;

        // Nothing passed before now is fired; all passed after it, to a
        // buffer that ends before the next poll.
        state.LastPolled = state.Position;
        state.WasPlaying = state.Playing;
    }
}

void SoftwareAudioBuffer::Stop() noexcept
{
    SoftwareAudioState& state = *state_;
    const std::lock_guard lock(state.Lock);
    const std::uint64_t now = Now(state);

    // Account for complete loops before settling to a wrapped position.
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.LastPolled = state.Position;
    state.Playing = false;

    // Signal a manual stop once, unless the first pass already saw the end.
    Pass(state, now, state.WasPlaying);
}

bool SoftwareAudioBuffer::SetPosition(std::uint32_t position) noexcept
{
    SoftwareAudioState& state = *state_;
    const std::uint32_t aligned = AlignDown(position, state.BlockAlign);
    if(aligned >= state.PlayableBytes)
    {
        return false;
    }

    const std::lock_guard lock(state.Lock);
    const std::uint64_t now = Now(state);
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.Voice.phase = static_cast<std::uint64_t>(aligned / state.BlockAlign) * OutputRate;
    state.Position = aligned;
    state.LastPolled = aligned;
    state.StartClock = now > state.MixedUntil ? now : state.MixedUntil;
    return true;
}

void SoftwareAudioBuffer::GetPosition(std::uint32_t& play, std::uint32_t& write) const noexcept
{
    SoftwareAudioState& state = *state_;
    const std::shared_lock lock(state.Lock);
    const std::uint64_t now = Now(state);

    bool playing = false;
    const std::uint32_t cursor = Cursor(state, now, playing);
    play = cursor;
    if(playing && state.Committed)
    {
        const auto mixed = state.Voice.phase / OutputRate;
        write = Wrap(state, mixed * state.BlockAlign);
    }
    else
    {
        const auto lead = kWriteCursorLeadTicks * state.BytesPerSecond / kTicksPerSecond;
        write = playing ? Wrap(state, cursor + lead) : cursor;
    }
}

bool SoftwareAudioBuffer::IsPlaying() const noexcept
{
    SoftwareAudioState& state = *state_;
    const std::shared_lock lock(state.Lock);
    const std::uint64_t now = Now(state);
    bool playing = false;
    Cursor(state, now, playing);
    return playing;
}

static void UpdateFrequency(SoftwareAudioState& state, std::uint32_t frequency, std::uint32_t formatRate) noexcept
{
    // Reapplying pan or volume also sends the current rate. Do not lose
    // a fractional frame by settling the cursor at every such update.
    if(state.Frequency == frequency && state.FormatRate == formatRate)
    {
        return;
    }
    // The new rate applies from here.
    const std::uint64_t now = Now(state);
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.LastPolled = state.Position;

    state.Voice.frequency = frequency;
    state.Frequency = frequency;
    state.FormatRate = formatRate;
}

void SoftwareAudioBuffer::SetFrequency(std::uint32_t frequency, std::uint32_t formatRate) noexcept
{
    const std::lock_guard lock(state_->Lock);
    UpdateFrequency(*state_, frequency, formatRate);
}

void SoftwareAudioBuffer::SetVoice(StereoLevels levels, std::uint32_t frequency, std::uint32_t formatRate) noexcept
{
    const std::lock_guard lock(state_->Lock);
    if(!state_->HasLevels || state_->Levels != levels)
    {
        state_->Voice.SetLevels(levels);
        state_->Levels = levels;
        state_->HasLevels = true;
    }
    UpdateFrequency(*state_, frequency, formatRate);
}

bool SoftwareAudioBuffer::SetNotifications(const AudioNotification* notifications,
                                           std::uint32_t count)
{
    if(count > kAudioMaxNotifications || (count != 0 && notifications == nullptr))
    {
        return false;
    }

    std::unique_ptr<AudioNotification[]> pending;
    if(count)
    {
        pending.reset(new(std::nothrow) AudioNotification[count]);
        if(!pending)
        {
            return false;
        }
        for(std::uint32_t i = 0; i < count; ++i)
        {
            if(!notifications[i].event)
            {
                return false;
            }
            pending[i] = notifications[i];
        }
    }

    // Serialize replacement with removal without holding the buffer lock
    // while waiting for an in-flight poll to finish.
    auto& state = *state_;
    const std::lock_guard registration(state.RegistrationLock);
    if(count)
    {
        if(!g_Notifications.Add(state))
        {
            return false;
        }
    }
    else
    {
        g_Notifications.Remove(state);
    }

    const std::lock_guard lock(state.Lock);
    const auto now = Now(state);
    state.Notifications.swap(pending);
    state.NotificationCount = count;

    // Nothing passed before the notifications stood is fired.
    const bool playing = Settle(state, now);
    state.LastPolled = state.Position;
    state.WasPlaying = playing;
    return true;
}

void SoftwareAudioBuffer::Poll() noexcept
{
    PollBuffer(*state_);
}

void SoftwareAudioBuffer::PollAll() noexcept
{
    g_Notifications.PollAll();
}

void SoftwareAudioBuffer::SetClock(AudioClock clock) noexcept
{
    g_Clock = clock ? clock : SteadyClock;
}

void SoftwareAudioBuffer::SetNotificationTimerEnabled(bool enabled) noexcept
{
    g_Notifications.SetEnabled(enabled);
}
} // namespace cxbx::audio
