// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_audio.h"
#include "core/ac97.h"
#include <exception>
#include "hw/nv2a_device_state.h"

#include <chrono>
#include <map>
#include <memory>

namespace cxbx::portable
{
class GuestMemory : public GuestCpu
{
  public:
    GuestMemory(uc_engine* engine, GuestAudio& output);
    ~GuestMemory();
    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;

    Word Call(Word ordinal, const Word* args);
    void Tick();
    bool Transfer(Word address, void* dest, const void* source, Word bytes) const;

  private:
    GuestAudio& audioOutput;
    audio::Ac97 codec;
    std::exception_ptr failure;
    std::array<Word, 1024> network{};
    static void Pcm(void* context, Word descriptor) noexcept;
    struct Mapping
    {
        Word size;
        Word protection;
        std::unique_ptr<std::uint8_t[]> physical;
    };
    std::map<Word, Mapping> blocks;
    std::unique_ptr<nv2a::DeviceState> gpu = std::make_unique<nv2a::DeviceState>();
    std::chrono::steady_clock::time_point frame = std::chrono::steady_clock::now();

    Word Allocate(Word base, Word size, Word protection, bool contiguous, Word alignment, Word limit);
    void Release(Word base);
    Word Physical(Word address) const;
};
} // namespace cxbx::portable
