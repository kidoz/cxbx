#include "win32/null_audio.h"

#include <windows.h>

#include <new>
#include <utility>

namespace cxbx::audio
{
struct NullAudioNotificationHandle
{
    std::uint32_t position;

    // A handle of this buffer's to the event (the title's handle is
    // duplicated), closed when the notification goes.
    void* event;
};

struct NullAudioState
{
    SRWLOCK Lock = SRWLOCK_INIT;
    std::unique_ptr<std::uint8_t[]> Memory;

    // The memory, as it was asked for, and the whole frames in it: the
    // cursor never leaves them.
    std::uint32_t Bytes;
    std::uint32_t PlayableBytes;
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

    std::unique_ptr<NullAudioNotificationHandle[]> Notifications;
    std::uint32_t NotificationCount = 0;

    // On the list of the buffers the timer polls.
    bool Polled = false;
    NullAudioState* NextPolled = nullptr;
    // Unwrapped byte position within the current rate/seek segment.
    std::uint64_t LastPolled = 0;
    bool WasPlaying = false;

    NullAudioState(std::unique_ptr<std::uint8_t[]> memory, std::uint32_t bytes,
                   std::uint32_t bytesPerSecond, std::uint32_t blockAlign) noexcept
        : Memory(std::move(memory)), Bytes(bytes),
          PlayableBytes(bytes / blockAlign * blockAlign), BytesPerSecond(bytesPerSecond),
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

// How often the buffers that have notifications are polled.
constexpr DWORD kPollMilliseconds = 10;

std::uint64_t PerformanceCounterClock() noexcept
{
    static const std::uint64_t frequency = []() noexcept -> std::uint64_t
    {
        LARGE_INTEGER value;
        return QueryPerformanceFrequency(&value)
                   ? static_cast<std::uint64_t>(value.QuadPart)
                   : 0;
    }();

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if(frequency == 0 || now.QuadPart <= 0)
    {
        return 0;
    }

    const std::uint64_t ticks = static_cast<std::uint64_t>(now.QuadPart);
    return ticks / frequency * kTicksPerSecond +
           ticks % frequency * kTicksPerSecond / frequency;
}

NullAudioClock g_Clock = PerformanceCounterClock;

// The buffers that have notifications, and the timer that polls them.
SRWLOCK g_PolledLock = SRWLOCK_INIT;
NullAudioState* g_Polled = nullptr;
HANDLE g_Timer = nullptr;
bool g_TimerEnabled = true;

VOID NTAPI PollTimer(PVOID parameter, BOOLEAN timerOrWaitFired)
{
    (void)parameter;
    (void)timerOrWaitFired;
    NullAudioBuffer::PollAll();
}

// Starts the timer while there is a buffer to poll and the timer is enabled.
// Under g_PolledLock.
void StartTimer() noexcept
{
    if(g_Timer == nullptr && g_TimerEnabled)
    {
        CreateTimerQueueTimer(&g_Timer, nullptr, PollTimer, nullptr, kPollMilliseconds,
                              kPollMilliseconds, WT_EXECUTEINTIMERTHREAD);
    }
}

// Deletes the timer without waiting: a poll on its way finds what it finds.
void ReleaseTimer() noexcept
{
    HANDLE timer = g_Timer;
    g_Timer = nullptr;
    if(timer != nullptr)
    {
        DeleteTimerQueueTimer(nullptr, timer, nullptr);
    }
}

// Takes a buffer off the list of the polled ones. Under g_PolledLock.
void Unpoll(NullAudioState& state) noexcept
{
    if(!state.Polled)
    {
        return;
    }

    NullAudioState** link = &g_Polled;
    while(*link != nullptr && *link != &state)
    {
        link = &((*link)->NextPolled);
    }

    if(*link != nullptr)
    {
        *link = state.NextPolled;
    }

    state.Polled = false;
}

// Puts a buffer on the list of the polled ones, and starts the timer when
// the list was empty. Under g_PolledLock.
void Enpoll(NullAudioState& state) noexcept
{
    if(!state.Polled)
    {
        state.NextPolled = g_Polled;
        g_Polled = &state;
        state.Polled = true;
    }

    StartTimer();
}

std::uint32_t AlignDown(std::uint64_t value, std::uint32_t alignment) noexcept
{
    return static_cast<std::uint32_t>(value / alignment * alignment);
}

// A cursor: inside the buffer, on a block boundary.
std::uint32_t Wrap(const NullAudioState& state, std::uint64_t value) noexcept
{
    return AlignDown(value % state.PlayableBytes, state.BlockAlign);
}

std::uint64_t ElapsedBytes(const NullAudioState& state, std::uint64_t now) noexcept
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
std::uint32_t Cursor(const NullAudioState& state, std::uint64_t now, bool& playing) noexcept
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
bool Settle(NullAudioState& state, std::uint64_t now) noexcept
{
    bool playing = false;
    state.Position = Cursor(state, now, playing);
    state.StartClock = now;
    if(!playing)
    {
        state.Playing = false;
    }

    return playing;
}

// Fires the notifications the cursor has passed since the last pass, and
// the stop notification when playback has ended or stopped. Under the
// buffer's lock.
void Pass(NullAudioState& state, std::uint64_t now, bool wasPlaying) noexcept
{
    bool playing = false;
    const auto cursor = Cursor(state, now, playing);
    const auto raw = playing && state.Looping ? state.Position + ElapsedBytes(state, now) : cursor;
    const auto current = raw / state.BlockAlign * state.BlockAlign;
    if(wasPlaying)
    {
        const auto passed = current >= state.LastPolled ? current - state.LastPolled : 0;
        const auto previous = state.LastPolled % state.PlayableBytes;
        for(std::uint32_t i = 0; i < state.NotificationCount; ++i)
        {
            const NullAudioNotificationHandle& notification = state.Notifications[i];
            const bool stop = notification.position == kNullAudioNotifyStop;
            if(stop ? playing : notification.position >= state.PlayableBytes)
            {
                continue;
            }

            const auto distance = (static_cast<std::uint64_t>(notification.position) +
                                   state.PlayableBytes - previous) % state.PlayableBytes;
            if(stop || passed >= state.PlayableBytes || (distance != 0 && distance <= passed))
            {
                SetEvent(static_cast<HANDLE>(notification.event));
            }
        }
    }

    state.LastPolled = current;
    state.WasPlaying = playing;
}
} // namespace

NullAudioBuffer::NullAudioBuffer(std::unique_ptr<NullAudioState> state) noexcept
    : state_(std::move(state))
{
}

NullAudioBuffer::~NullAudioBuffer()
{
    // Off the list before the memory goes: a poll on its way finds nothing.
    AcquireSRWLockExclusive(&g_PolledLock);
    Unpoll(*state_);
    if(g_Polled == nullptr)
    {
        ReleaseTimer();
    }

    ReleaseSRWLockExclusive(&g_PolledLock);

    for(std::uint32_t i = 0; i < state_->NotificationCount; ++i)
    {
        CloseHandle(static_cast<HANDLE>(state_->Notifications[i].event));
    }
}

std::unique_ptr<NullAudioBuffer> NullAudioBuffer::Create(std::uint32_t bytes,
                                                         std::uint32_t bytesPerSecond,
                                                         std::uint32_t blockAlign) noexcept
{
    if(blockAlign == 0 || bytes < blockAlign || bytesPerSecond == 0)
    {
        return nullptr;
    }

    std::unique_ptr<std::uint8_t[]> memory(new(std::nothrow) std::uint8_t[bytes]());
    std::unique_ptr<NullAudioState> state(
        new(std::nothrow) NullAudioState(std::move(memory), bytes, bytesPerSecond, blockAlign));
    if(state == nullptr || state->Memory == nullptr)
    {
        return nullptr;
    }

    return std::unique_ptr<NullAudioBuffer>(new(std::nothrow) NullAudioBuffer(std::move(state)));
}

std::uint32_t NullAudioBuffer::Bytes() const noexcept
{
    return state_->Bytes;
}

bool NullAudioBuffer::Lock(std::uint32_t offset, std::uint32_t bytes, std::uint32_t flags,
                           std::uint8_t*& first, std::uint32_t& firstBytes,
                           std::uint8_t*& second, std::uint32_t& secondBytes) noexcept
{
    NullAudioState& state = *state_;
    if((flags & NullAudioLockEntireBuffer) != 0)
    {
        offset = 0;
        bytes = state.Bytes;
    }
    else if((flags & NullAudioLockFromWriteCursor) != 0)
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

void NullAudioBuffer::Play(bool looping) noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);

    Pass(state, now, state.WasPlaying);
    const bool playing = Settle(state, now);
    state.LastPolled = state.Position;
    state.Looping = looping;
    if(!playing)
    {
        state.Playing = looping || state.Position < state.PlayableBytes;
        state.StartClock = now;

        // Nothing passed before now is fired; all passed after it, to a
        // buffer that ends before the next poll.
        state.LastPolled = state.Position;
        state.WasPlaying = state.Playing;
    }

    ReleaseSRWLockExclusive(&state.Lock);
}

void NullAudioBuffer::Stop() noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);

    // Account for complete loops before settling to a wrapped position.
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.LastPolled = state.Position;
    state.Playing = false;

    // Signal a manual stop once, unless the first pass already saw the end.
    Pass(state, now, state.WasPlaying);
    ReleaseSRWLockExclusive(&state.Lock);
}

bool NullAudioBuffer::SetPosition(std::uint32_t position) noexcept
{
    NullAudioState& state = *state_;
    const std::uint32_t aligned = AlignDown(position, state.BlockAlign);
    if(aligned >= state.PlayableBytes)
    {
        return false;
    }

    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.Position = aligned;
    state.LastPolled = aligned;
    state.StartClock = now;
    ReleaseSRWLockExclusive(&state.Lock);
    return true;
}

void NullAudioBuffer::GetPosition(std::uint32_t& play, std::uint32_t& write) const noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockShared(&state.Lock);

    bool playing = false;
    const std::uint32_t cursor = Cursor(state, now, playing);
    play = cursor;
    write = playing
                ? Wrap(state, static_cast<std::uint64_t>(cursor) +
                                  kWriteCursorLeadTicks * state.BytesPerSecond / kTicksPerSecond)
                : cursor;
    ReleaseSRWLockShared(&state.Lock);
}

bool NullAudioBuffer::IsPlaying() const noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockShared(&state.Lock);
    bool playing = false;
    Cursor(state, now, playing);
    ReleaseSRWLockShared(&state.Lock);
    return playing;
}

void NullAudioBuffer::SetFrequency(std::uint32_t frequency, std::uint32_t formatRate) noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);

    // The new rate applies from here.
    Pass(state, now, state.WasPlaying);
    Settle(state, now);
    state.LastPolled = state.Position;

    state.Frequency = frequency;
    state.FormatRate = formatRate;
    ReleaseSRWLockExclusive(&state.Lock);
}

bool NullAudioBuffer::SetNotifications(const NullAudioNotification* notifications,
                                       std::uint32_t count)
{
    if(count > kNullAudioMaxNotifications || (count != 0 && notifications == nullptr))
    {
        return false;
    }

    NullAudioState& state = *state_;
    const bool standing = count != 0;

    // The handles of this buffer first, so a failure leaves what stands.
    std::unique_ptr<NullAudioNotificationHandle[]> handles;
    if(standing)
    {
        handles.reset(new(std::nothrow) NullAudioNotificationHandle[count]());
        if(handles == nullptr)
        {
            return false;
        }

        for(std::uint32_t i = 0; i < count; ++i)
        {
            HANDLE event = nullptr;
            if(notifications[i].event == nullptr ||
               !DuplicateHandle(GetCurrentProcess(),
                                static_cast<HANDLE>(notifications[i].event),
                                GetCurrentProcess(), &event, 0, FALSE,
                                DUPLICATE_SAME_ACCESS))
            {
                while(i-- != 0)
                {
                    CloseHandle(static_cast<HANDLE>(handles[i].event));
                }

                return false;
            }

            handles[i].position = notifications[i].position;
            handles[i].event = event;
        }
    }

    AcquireSRWLockExclusive(&g_PolledLock);
    if(standing)
    {
        Enpoll(state);
    }
    else
    {
        Unpoll(state);
        if(g_Polled == nullptr)
        {
            ReleaseTimer();
        }
    }

    ReleaseSRWLockExclusive(&g_PolledLock);

    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);
    for(std::uint32_t i = 0; i < state.NotificationCount; ++i)
    {
        CloseHandle(static_cast<HANDLE>(state.Notifications[i].event));
    }

    state.Notifications = std::move(handles);
    state.NotificationCount = standing ? count : 0;

    // Nothing passed before the notifications stood is fired.
    const bool playing = Settle(state, now);
    state.LastPolled = state.Position;
    state.WasPlaying = playing;
    ReleaseSRWLockExclusive(&state.Lock);
    return true;
}

void NullAudioBuffer::Poll() noexcept
{
    NullAudioState& state = *state_;
    const std::uint64_t now = g_Clock();
    AcquireSRWLockExclusive(&state.Lock);
    Pass(state, now, state.WasPlaying);
    ReleaseSRWLockExclusive(&state.Lock);
}

void NullAudioBuffer::PollAll() noexcept
{
    AcquireSRWLockShared(&g_PolledLock);
    for(NullAudioState* state = g_Polled; state != nullptr; state = state->NextPolled)
    {
        const std::uint64_t now = g_Clock();
        AcquireSRWLockExclusive(&state->Lock);
        Pass(*state, now, state->WasPlaying);
        ReleaseSRWLockExclusive(&state->Lock);
    }

    ReleaseSRWLockShared(&g_PolledLock);
}

void NullAudioBuffer::SetClock(NullAudioClock clock) noexcept
{
    g_Clock = clock != nullptr ? clock : PerformanceCounterClock;
}

void NullAudioBuffer::SetNotificationTimerEnabled(bool enabled) noexcept
{
    AcquireSRWLockExclusive(&g_PolledLock);
    g_TimerEnabled = enabled;
    if(!enabled || g_Polled == nullptr)
    {
        ReleaseTimer();
    }
    else
    {
        StartTimer();
    }

    ReleaseSRWLockExclusive(&g_PolledLock);
}
} // namespace cxbx::audio
