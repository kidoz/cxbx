// SPDX-License-Identifier: MIT
#pragma once

#include <unicorn/unicorn.h>
#include <cstdint>
#include <stdexcept>

namespace cxbx::portable
{
using Word = std::uint32_t;
inline constexpr Word Gateway = 0x90010000;
inline constexpr Word KernelData = Gateway + 4096;
inline constexpr Word TickCount = KernelData;
inline constexpr Word TimeIncrement = KernelData + 4;
inline constexpr Word Hardware = KernelData + 8;
inline constexpr Word Version = KernelData + 16;
inline constexpr Word InterruptTime = KernelData + 24;
inline constexpr Word SystemTime = KernelData + 32;
inline constexpr Word LaunchDataPage = KernelData + 40;
inline constexpr Word MutantType = KernelData + 0x700;
inline constexpr Word SemaphoreType = KernelData + 0x720;
inline constexpr Word TimerType = KernelData + 0x740;
inline constexpr Word CompletionType = KernelData + 0x760;
inline constexpr Word EventType = KernelData + 0x640;
inline constexpr Word DirectoryType = KernelData + 0x660;
inline constexpr Word ThreadType = KernelData + 64;
inline constexpr Word ImageFileName = KernelData + 128;
inline constexpr Word CachePartitions = KernelData + 44;
inline constexpr Word VideoMode = KernelData + 48;
inline constexpr Word HdKey = KernelData + 80;
inline constexpr Word IdeChannel = KernelData + 0x500;
inline constexpr Word SynchronizeReturn = Gateway + 0xfe4;
inline constexpr Word ShutdownReturn = Gateway + 0xfe8;
inline constexpr Word ThreadReturn = Gateway + 0xffc;
inline constexpr Word IoReturn = Gateway + 0xfec;
inline constexpr Word ApcReturn = Gateway + 0xff0;
inline constexpr Word CallbackReturn = Gateway + 0xff4;
inline constexpr Word HandlerReturn = Gateway + 0xff8;
inline constexpr Word InvalidHandle = 0xc0000008;
inline constexpr Word Unsupported = 0xc00000bb;
inline constexpr Word InvalidParameter = 0xc000000d;

inline void Check(uc_err error)
{
    if(error != UC_ERR_OK)
    {
        throw std::runtime_error(uc_strerror(error));
    }
}

struct GuestCpu
{
    uc_engine* cpu;

    template <class T>
    T Read(Word address) const
    {
        T value{};
        Check(uc_mem_read(cpu, address, &value, sizeof(value)));
        return value;
    }

    template <class T>
    void Write(Word address, const T& value) const
    {
        Check(uc_mem_write(cpu, address, &value, sizeof(value)));
    }

    Word Reg(int id) const
    {
        Word value = 0;
        Check(uc_reg_read(cpu, id, &value));
        return value;
    }

    void Set(int id, Word value) const
    {
        Check(uc_reg_write(cpu, id, &value));
    }
};
} // namespace cxbx::portable
