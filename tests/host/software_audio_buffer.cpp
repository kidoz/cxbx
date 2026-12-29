#include "core/software_audio_buffer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <cstdint>
#include <cstring>
#include <memory>

namespace
{
using cxbx::audio::AudioLockEntireBuffer;
using cxbx::audio::AudioLockFromWriteCursor;
using cxbx::audio::AudioNotification;
using cxbx::audio::kAudioNotifyStop;
using cxbx::audio::SoftwareAudioBuffer;

// A buffer of 1000 bytes, 1000 bytes a second, 4 bytes to a frame: a byte a
// millisecond, a cursor on a 4 ms boundary.
constexpr std::uint32_t kBufferBytes = 1000;

std::uint64_t g_Now = 0;

std::uint64_t FakeClock() noexcept
{
    return g_Now;
}

struct TestEvent final : cxbx::audio::AudioEvent
{
    std::mutex mutex;
    std::condition_variable changed;
    bool signalled = false;

    void Signal() noexcept override
    {
        const std::lock_guard lock(mutex);
        signalled = true;
        changed.notify_all();
    }
};

struct Event
{
    std::shared_ptr<TestEvent> handle = std::make_shared<TestEvent>();

    bool Set() const
    {
        const std::lock_guard lock(handle->mutex);
        return handle->signalled;
    }

    void Reset() const
    {
        const std::lock_guard lock(handle->mutex);
        handle->signalled = false;
    }

    bool Wait() const
    {
        std::unique_lock lock(handle->mutex);
        return handle->changed.wait_for(lock, std::chrono::seconds(5), [this]
                                        { return handle->signalled; });
    }
};

std::uint64_t Milliseconds(std::uint64_t count) noexcept
{
    return count * 10000;
}

// Sets the position to the start, which a buffer always takes.
void ToStart(SoftwareAudioBuffer& buffer) noexcept
{
    static_cast<void>(buffer.SetPosition(0));
}

bool PositionIs(const SoftwareAudioBuffer& buffer, std::uint32_t play, std::uint32_t write)
{
    std::uint32_t gotPlay = 1;
    std::uint32_t gotWrite = 1;
    buffer.GetPosition(gotPlay, gotWrite);
    return gotPlay == play && gotWrite == write;
}

// A lock that succeeds: the first part at `firstOffset` from the memory,
// the second (if any) at its start.
bool LockIs(SoftwareAudioBuffer& buffer, std::uint32_t offset, std::uint32_t bytes,
            std::uint32_t flags, const std::uint8_t* base, std::uint32_t firstOffset,
            std::uint32_t firstBytes, std::uint32_t secondBytes)
{
    std::uint8_t* first = nullptr;
    std::uint32_t gotFirstBytes = 0;
    std::uint8_t* second = nullptr;
    std::uint32_t gotSecondBytes = 0;
    if(!buffer.Lock(offset, bytes, flags, first, gotFirstBytes, second, gotSecondBytes))
    {
        return false;
    }

    return gotFirstBytes == firstBytes && first == base + firstOffset &&
           gotSecondBytes == secondBytes &&
           (secondBytes == 0 ? second == nullptr : second == base);
}
bool MixedPlayback()
{
    using namespace cxbx::audio;
    auto buffer = SoftwareAudioBuffer::Create(4, OutputRate, 1);
    if(!buffer || !buffer->EnableMixing({ 1, 8, OutputRate }, FakeClock))
    {
        return false;
    }
    std::uint8_t* first = nullptr;
    std::uint8_t* second = nullptr;
    std::uint32_t head = 0;
    std::uint32_t tail = 0;
    if(!buffer->Lock(2, 4, 0, first, head, second, tail) || head != 2 || tail != 2)
    {
        return false;
    }
    std::memset(first, 192, head);
    std::memset(second, 64, tail);
    buffer->Play(true);
    MixBlock block{};
    SoftwareAudioBuffer::MixAll(block, g_Now + Milliseconds(10));
    if(block[0] != 0 || !buffer->Commit(first, head, second, tail))
    {
        return false;
    }
    SoftwareAudioBuffer::MixAll(block, g_Now + Milliseconds(20));
    if(block[0] != -0.5f || block[4] != 0.5f)
    {
        return false;
    }
    buffer.reset();
    block.fill(0);
    SoftwareAudioBuffer::MixAll(block, g_Now + Milliseconds(30));
    return block[0] == 0;
}

bool LoopRegion()
{
    auto buffer = SoftwareAudioBuffer::Create(1000, 1000, 4);
    Event intro, loop, tail;
    const AudioNotification events[] = { { 4, intro.handle }, { 20, loop.handle }, { 60, tail.handle } };
    if(!buffer || !buffer->SetNotifications(events, 3) || !buffer->SetLoopRegion(20, 40) ||
       buffer->SetLoopRegion(2, 40) || buffer->SetLoopRegion(20, 39) ||
       buffer->SetLoopRegion(1000, 0) || buffer->SetLoopRegion(20, UINT32_MAX))
    {
        return false;
    }
    buffer->Play(true);
    g_Now += Milliseconds(52);
    buffer->Poll();
    if(!intro.Set() || !loop.Set() || tail.Set() || !PositionIs(*buffer, 52, 20))
    {
        return false;
    }
    intro.Reset();
    loop.Reset();
    g_Now += Milliseconds(88);
    buffer->Poll();
    return !intro.Set() && loop.Set() && !tail.Set() && PositionIs(*buffer, 20, 28) &&
           buffer->SetLoopRegion(20, 0);
}

bool ConcurrentRegistration()
{
    auto buffer = SoftwareAudioBuffer::Create(200, 1000, 4);
    if(!buffer)
    {
        return false;
    }
    buffer->Play(true);
    Event event;
    AudioNotification stop{ kAudioNotifyStop, event.handle };
    std::atomic<bool> ok = true;
    const auto replace = [&]
    {
        for(int i = 0; i < 20; ++i)
        {
            if(!buffer->SetNotifications(&stop, 1) || !buffer->SetNotifications(nullptr, 0))
            {
                ok = false;
            }
        }
    };
    {
        std::jthread other(replace);
        replace();
    }
    buffer->Stop();
    SoftwareAudioBuffer::PollAll();
    return ok && !event.Set() && event.handle.use_count() == 2;
}
} // namespace

int main()
{
    SoftwareAudioBuffer::SetClock(FakeClock);
    SoftwareAudioBuffer::SetNotificationTimerEnabled(false);

    Event quarter;
    Event half;
    Event stop;
    Event lap;
    Event late;
    Event brief;
    Event briefStop;
    Event kept;
    Event otherQuarter;
    Event otherStop;
    Event liveHalf;
    Event liveStop;

    // A buffer with less than a frame, nothing at all to play or no frame
    // cannot be had.
    if(SoftwareAudioBuffer::Create(0, 1000, 4) != nullptr ||
       SoftwareAudioBuffer::Create(3, 1000, 4) != nullptr ||
       SoftwareAudioBuffer::Create(kBufferBytes, 0, 4) != nullptr ||
       SoftwareAudioBuffer::Create(kBufferBytes, 1000, 0) != nullptr)
    {
        return 2;
    }

    // A size that is not a whole number of frames is memory to lock and
    // fill as it is; the cursor stops at the last whole frame.
    {
        std::unique_ptr<SoftwareAudioBuffer> ragged = SoftwareAudioBuffer::Create(kBufferBytes + 2, 1000, 4);
        if(ragged == nullptr || ragged->Bytes() != kBufferBytes + 2)
        {
            return 2;
        }

        std::uint8_t* first = nullptr;
        std::uint32_t firstBytes = 0;
        std::uint8_t* second = nullptr;
        std::uint32_t secondBytes = 0;
        g_Now = Milliseconds(1000);
        ragged->Play(false);
        g_Now += Milliseconds(1200);
        std::uint32_t play = 1;
        std::uint32_t write = 1;
        ragged->GetPosition(play, write);
        if(!ragged->Lock(0, 0, AudioLockEntireBuffer, first, firstBytes, second, secondBytes) ||
           firstBytes != kBufferBytes + 2 || second != nullptr || play != kBufferBytes ||
           write != kBufferBytes || ragged->IsPlaying())
        {
            return 2;
        }
    }

    std::unique_ptr<SoftwareAudioBuffer> buffer = SoftwareAudioBuffer::Create(kBufferBytes, 1000, 4);
    if(buffer == nullptr || buffer->Bytes() != kBufferBytes)
    {
        return 3;
    }

    // The whole buffer is one part, from the start of the memory.
    std::uint8_t* base = nullptr;
    std::uint32_t firstBytes = 0;
    std::uint8_t* second = nullptr;
    std::uint32_t secondBytes = 0;
    if(!buffer->Lock(0, kBufferBytes, 0, base, firstBytes, second, secondBytes) ||
       base == nullptr || firstBytes != kBufferBytes || second != nullptr || secondBytes != 0)
    {
        return 4;
    }

    if(!LockIs(*buffer, 100, 200, 0, base, 100, 200, 0))
    {
        return 5;
    }

    // A region that runs past the end comes in two parts.
    if(!LockIs(*buffer, 900, 200, 0, base, 900, 100, 100))
    {
        return 6;
    }

    if(!LockIs(*buffer, 500, 7, AudioLockEntireBuffer, base, 0, kBufferBytes, 0))
    {
        return 7;
    }

    // A region of nothing, or one that does not fit, is refused and leaves
    // the parts alone.
    {
        std::uint8_t* first = base;
        std::uint32_t gotFirstBytes = 1;
        std::uint8_t* gotSecond = base;
        std::uint32_t gotSecondBytes = 1;
        const std::uint32_t refused[3][2] = {
            { 100, 0 },
            { 0, kBufferBytes + 4 },
            { kBufferBytes, 4 },
        };
        for(const auto& region : refused)
        {
            if(buffer->Lock(region[0], region[1], 0, first, gotFirstBytes, gotSecond,
                            gotSecondBytes))
            {
                return 8;
            }
        }

        if(first != base || gotFirstBytes != 1 || gotSecond != base || gotSecondBytes != 1)
        {
            return 8;
        }
    }

    // The memory keeps what is written to it.
    std::uint8_t* first = nullptr;
    if(!buffer->Lock(100, 200, 0, first, firstBytes, second, secondBytes))
    {
        return 9;
    }

    std::memset(first, 0x5A, 200);
    if(!buffer->Lock(250, 10, 0, first, firstBytes, second, secondBytes))
    {
        return 9;
    }

    for(std::uint32_t i = 0; i < 10; ++i)
    {
        if(first[i] != 0x5A)
        {
            return 9;
        }
    }

    // From the write cursor of a buffer that does not play.
    if(!buffer->SetPosition(300) ||
       !LockIs(*buffer, 0, 200, AudioLockFromWriteCursor, base, 300, 200, 0))
    {
        return 10;
    }

    // The cursor advances by the clock; the write cursor runs ahead of it.
    g_Now = Milliseconds(5000);
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    if(!PositionIs(*buffer, 100, 108) || !buffer->IsPlaying())
    {
        return 11;
    }

    // On a frame boundary.
    g_Now += Milliseconds(2);
    if(!PositionIs(*buffer, 100, 108))
    {
        return 12;
    }

    g_Now += Milliseconds(250);
    if(!PositionIs(*buffer, 352, 360))
    {
        return 12;
    }

    if(!LockIs(*buffer, 0, 200, AudioLockFromWriteCursor, base, 360, 200, 0))
    {
        return 13;
    }

    // A buffer that does not loop ends at its end, and stays there: played
    // again, it stays finished.
    g_Now = Milliseconds(6000);
    if(!PositionIs(*buffer, kBufferBytes, kBufferBytes) || buffer->IsPlaying())
    {
        return 14;
    }

    g_Now += Milliseconds(500);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    if(buffer->IsPlaying() || !PositionIs(*buffer, kBufferBytes, kBufferBytes))
    {
        return 14;
    }

    // Played looping, it starts over.
    buffer->Play(true);
    g_Now += Milliseconds(1234);
    if(!PositionIs(*buffer, 232, 240) || !buffer->IsPlaying())
    {
        return 15;
    }

    // Played again while it plays, the new looping applies.
    buffer->Play(false);
    g_Now += Milliseconds(1000);
    if(buffer->IsPlaying() || !PositionIs(*buffer, kBufferBytes, kBufferBytes))
    {
        return 16;
    }

    // Stopped, the cursor stays, and a later play goes on from there.
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(252);
    buffer->Stop();
    if(!PositionIs(*buffer, 252, 252) || buffer->IsPlaying())
    {
        return 17;
    }

    g_Now += Milliseconds(500);
    if(!PositionIs(*buffer, 252, 252))
    {
        return 17;
    }

    buffer->Play(false);
    g_Now += Milliseconds(248);
    if(!PositionIs(*buffer, 500, 508) || !buffer->IsPlaying())
    {
        return 17;
    }

    buffer->Stop();

    // The position is set on a frame boundary; past the end it is refused.
    if(!buffer->SetPosition(602) || !PositionIs(*buffer, 600, 600))
    {
        return 18;
    }

    if(buffer->SetPosition(kBufferBytes) || buffer->SetPosition(0xFFFFFFFFu))
    {
        return 18;
    }

    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    if(!buffer->SetPosition(800))
    {
        return 18;
    }

    g_Now += Milliseconds(100);
    if(!PositionIs(*buffer, 900, 908))
    {
        return 18;
    }

    buffer->Stop();

    // The frequency scales the cursor, from when it is set.
    ToStart(*buffer);
    buffer->SetFrequency(1000, 1000);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    if(!PositionIs(*buffer, 100, 108))
    {
        return 19;
    }

    buffer->SetFrequency(2000, 1000);
    g_Now += Milliseconds(100);
    if(!PositionIs(*buffer, 300, 308))
    {
        return 19;
    }

    buffer->SetFrequency(500, 1000);
    g_Now += Milliseconds(100);
    if(!PositionIs(*buffer, 348, 356))
    {
        return 19;
    }

    buffer->Stop();

    // The notifications fire as the cursor passes them, and the stop
    // notification when the buffer ends.
    AudioNotification notifications[3] = {
        { 250, quarter.handle },
        { 500, half.handle },
        { kAudioNotifyStop, stop.handle },
    };
    if(!buffer->SetNotifications(notifications, 3))
    {
        return 20;
    }

    buffer->SetFrequency(1000, 1000);
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(300);
    buffer->Poll();
    if(!quarter.Set() || half.Set() || stop.Set())
    {
        return 21;
    }

    g_Now += Milliseconds(300);
    buffer->Poll();
    if(!half.Set() || stop.Set())
    {
        return 22;
    }

    g_Now += Milliseconds(600);
    buffer->Poll();
    if(!stop.Set() || buffer->IsPlaying())
    {
        return 23;
    }

    // Stop fires the stop notification at once.
    stop.Reset();
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    buffer->Stop();
    if(!stop.Set())
    {
        return 24;
    }

    // Also when no poll came between the play and the stop.
    stop.Reset();
    buffer->Play(false);
    buffer->Stop();
    if(!stop.Set())
    {
        return 25;
    }

    // A looping buffer fires the same notification on every pass.
    const AudioNotification lapNotification[1] = { { 900, lap.handle } };
    if(!buffer->SetNotifications(lapNotification, 1))
    {
        return 26;
    }

    ToStart(*buffer);
    buffer->Play(true);
    g_Now += Milliseconds(950);
    buffer->Poll();
    if(!lap.Set())
    {
        return 27;
    }

    lap.Reset();
    g_Now += Milliseconds(900);
    buffer->Poll();
    if(lap.Set())
    {
        return 28;
    }

    g_Now += Milliseconds(100);
    buffer->Poll();
    if(!lap.Set())
    {
        return 29;
    }

    buffer->Stop();

    // The timer can observe exactly the same cursor after one or more laps.
    auto shortLoop = SoftwareAudioBuffer::Create(1920, 192000, 4);
    const AudioNotification midpoint{ 960, lap.handle };
    if(!shortLoop || !shortLoop->SetNotifications(&midpoint, 1))
    {
        return 81;
    }
    shortLoop->Play(true);
    for(const auto elapsed : { 10u, 20u })
    {
        lap.Reset();
        g_Now += Milliseconds(elapsed);
        shortLoop->Poll();
        if(!lap.Set())
        {
            return 82;
        }
    }
    lap.Reset();
    shortLoop->Poll();
    if(lap.Set())
    {
        return 83;
    }
    shortLoop.reset();

    // Nothing passed before the notifications stood is fired: this one is
    // already behind the cursor.
    const AudioNotification lateNotification[1] = { { 400, late.handle } };
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(500);
    if(!buffer->SetNotifications(lateNotification, 1))
    {
        return 30;
    }

    g_Now += Milliseconds(100);
    buffer->Poll();
    if(late.Set())
    {
        return 31;
    }

    buffer->Stop();

    // A buffer that ends before any poll still fires what was passed.
    const AudioNotification briefNotifications[2] = {
        { 250, brief.handle },
        { kAudioNotifyStop, briefStop.handle },
    };
    if(!buffer->SetNotifications(briefNotifications, 2))
    {
        return 32;
    }

    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(1200);
    buffer->Poll();
    if(!brief.Set() || !briefStop.Set())
    {
        return 33;
    }

    // Stopped after it ended, and still before any poll: the stop fires all
    // the same.
    brief.Reset();
    briefStop.Reset();
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(1200);
    buffer->Stop();
    if(!briefStop.Set() || !brief.Set())
    {
        return 34;
    }

    // Removed, nothing fires any more.
    brief.Reset();
    briefStop.Reset();
    if(!buffer->SetNotifications(nullptr, 0))
    {
        return 35;
    }

    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(100);
    buffer->Stop();
    buffer->Poll();
    if(brief.Set() || briefStop.Set())
    {
        return 36;
    }

    // An empty event fails the call and leaves the previous set armed.
    const AudioNotification keptNotification[1] = { { 250, kept.handle } };
    if(!buffer->SetNotifications(keptNotification, 1))
    {
        return 37;
    }

    const AudioNotification broken[1] = { { 500, nullptr } };
    if(buffer->SetNotifications(broken, 1))
    {
        return 38;
    }

    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(300);
    buffer->Poll();
    if(!kept.Set())
    {
        return 39;
    }

    buffer->Stop();

    // Every buffer that has notifications is polled.
    std::unique_ptr<SoftwareAudioBuffer> other = SoftwareAudioBuffer::Create(kBufferBytes, 1000, 4);
    if(other == nullptr)
    {
        return 40;
    }

    const AudioNotification otherNotifications[2] = {
        { 250, otherQuarter.handle },
        { kAudioNotifyStop, otherStop.handle },
    };
    kept.Reset();
    if(!buffer->SetNotifications(keptNotification, 1) ||
       !other->SetNotifications(otherNotifications, 2))
    {
        return 41;
    }

    ToStart(*buffer);
    buffer->Play(false);
    ToStart(*other);
    other->Play(false);
    g_Now += Milliseconds(300);
    SoftwareAudioBuffer::PollAll();
    if(!kept.Set() || !otherQuarter.Set() || otherStop.Set())
    {
        return 42;
    }

    g_Now += Milliseconds(800);
    SoftwareAudioBuffer::PollAll();
    if(!otherStop.Set())
    {
        return 43;
    }

    // A buffer that goes is polled no more; the rest still are.
    otherStop.Reset();
    otherQuarter.Reset();
    ToStart(*other);
    other->Play(false);
    other.reset();
    kept.Reset();
    ToStart(*buffer);
    buffer->Play(false);
    g_Now += Milliseconds(300);
    SoftwareAudioBuffer::PollAll();
    if(!kept.Set() || otherStop.Set())
    {
        return 44;
    }

    buffer->Stop();
    buffer.reset();

    if(!LoopRegion())
    {
        return 50;
    }

    // On the real clock, the timer delivers the notifications.
    SoftwareAudioBuffer::SetClock(nullptr);
    SoftwareAudioBuffer::SetNotificationTimerEnabled(true);
    {
        std::unique_ptr<SoftwareAudioBuffer> live = SoftwareAudioBuffer::Create(200, 1000, 4);
        if(live == nullptr)
        {
            return 45;
        }

        const AudioNotification liveNotifications[2] = {
            { 100, liveHalf.handle },
            { kAudioNotifyStop, liveStop.handle },
        };
        if(!live->SetNotifications(liveNotifications, 2))
        {
            return 45;
        }

        live->Play(false);
        if(!liveHalf.Wait())
        {
            return 46;
        }

        if(!liveStop.Wait())
        {
            return 47;
        }
    }

    if(!MixedPlayback())
    {
        return 48;
    }
    return ConcurrentRegistration() ? 0 : 49;
}
