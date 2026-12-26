// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <utility>

namespace cxbx::audio
{
// Registers are addressed relative to the MCPX audio codec BAR. Guest reads
// and the delivery thread share one clock so neither can retire a buffer twice.
class Ac97
{
  public:
    using Word = std::uint32_t;
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    using Completion = void (*)(void*, Word descriptor) noexcept;
    static constexpr Word Bytes = 4096;
    static constexpr auto Period = std::chrono::milliseconds(5);

    explicit Ac97(Completion pcm = nullptr, void* context = nullptr) : pcm(pcm), context(context) {}

    Word Read(Word offset, Time now = Clock::now())
    {
        const std::lock_guard lock(mutex);
        offset &= Bytes - 4;
        if(offset >= BusMaster)
        {
            Sync(now);
        }
        else
        {
            Register(Semaphore) = 0;
        }
        if(offset == Semaphore)
        {
            return std::exchange(Register(Semaphore), 0);
        }
        return Register(offset) | (offset == GlobalStatus ? CodecReady : 0);
    }

    void Write(Word offset, Word size, Word value, Time now = Clock::now())
    {
        const std::lock_guard lock(mutex);
        offset &= Bytes - 1;
        if(offset < BusMaster)
        {
            Register(Semaphore) = 0;
        }
        else
        {
            Sync(now);
        }
        if(size == 4 && offset == GlobalControl)
        {
            if(!(value & 6))
            {
                Register(offset) = value & 0x3f;
            }
        }
        else if(size == 4 && offset == GlobalStatus)
        {
            Register(offset) &= ~value;
        }
        else if(size == 1 && offset >= BusMaster && (offset & 15) == 11)
        {
            const Word control = (value & 2) ? 0 : value & 31;
            Store(offset, 1, control);
            if(!(control & Run))
            {
                Store(offset - 5, 2, Halted);
            }
        }
        else if(size == 2 && offset >= BusMaster && (offset & 15) == 6)
        {
            // Software acknowledges completion and FIFO error bits by writing ones.
            Register(offset) &= ~((value & 0x1c) << 16);
        }
        else
        {
            Store(offset, size, value);
        }
    }

    void Signal()
    {
        const std::lock_guard lock(mutex);
        Register(GlobalStatus) |= 0x40;
    }

    int Advance(Time now = Clock::now())
    {
        const std::lock_guard lock(mutex);
        Sync(now);
        return std::exchange(pending, 0);
    }

  private:
    static constexpr Word BusMaster = 0x100;
    static constexpr Word GlobalControl = 0x12c;
    static constexpr Word GlobalStatus = 0x130;
    static constexpr Word Semaphore = 0x134;
    static constexpr Word CodecReady = 0x100;
    static constexpr Word Run = 1, InterruptEnabled = 16;
    static constexpr Word Halted = 1, CurrentLast = 2, LastComplete = 4, Complete = 8;
    std::mutex mutex;
    std::array<Word, Bytes / 4> registers{};
    Time last{};
    int pending{};
    Completion pcm;
    void* context;

    Word& Register(Word offset) { return registers[offset / 4]; }

    void Store(Word offset, Word size, Word value)
    {
        const Word shift = (offset & 3) * 8;
        const Word mask = (size == 1 ? 0xffu : size == 2 ? 0xffffu
                                                         : UINT32_MAX)
                          << shift;
        auto& current = Register(offset);
        current = (current & ~mask) | ((value << shift) & mask);
    }

    void Sync(Time now)
    {
        if(last == Time{})
        {
            last = now;
        }
        if(now <= last)
        {
            return;
        }
        auto steps = (now - last) / Period;
        if(steps > 64)
        {
            steps = 64;
            last = now;
        }
        else
        {
            last += steps * Period;
        }
        while(steps-- > 0)
        {
            Step(0x100, 0x10); // PCM input
            Step(0x110, 0x40); // PCM output
            Step(0x170, 0x01); // S/PDIF
        }
    }

    void Step(Word channel, Word interrupt)
    {
        const auto control = Register(channel + 8) >> 24;
        if(!(control & Run))
        {
            return;
        }
        const Word indices = Register(channel + 4);
        Word current = indices & 31;
        const Word valid = (indices >> 8) & 31;
        Word status = indices >> 16;
        if((status & Halted) && current == valid)
        {
            return;
        }
        if((status & (Halted | CurrentLast)) == (Halted | CurrentLast))
        {
            // LVI advanced after the previous last descriptor had retired.
            current = (current + 1) & 31;
            Store(channel + 4, 1, current);
            Store(channel + 10, 1, (current + 1) & 31);
        }
        status &= ~(Halted | CurrentLast);
        if(pcm && channel == 0x110)
        {
            pcm(context, (Register(channel) & ~7u) + current * 8);
        }
        Store(channel + 8, 2, 0);
        if(current == valid)
        {
            status |= Halted | CurrentLast | LastComplete;
        }
        else
        {
            Store(channel + 4, 1, (current + 1) & 31);
            Store(channel + 10, 1, (current + 2) & 31);
        }
        Store(channel + 6, 2, status | Complete);
        Register(GlobalStatus) |= interrupt;
        if(control & InterruptEnabled)
        {
            ++pending;
        }
    }
};
} // namespace cxbx::audio
