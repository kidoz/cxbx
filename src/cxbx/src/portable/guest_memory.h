// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_image.h"
#include "guest_audio.h"
#include "core/ac97.h"
#include <exception>
#include "hw/nv2a_device_state.h"

#include <chrono>
#include <map>
#include <vector>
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
    Word Tick();
    void InitializeSections(GuestImage& image);
    Word ChangeSection(GuestImage& image, Word header, bool load);
    struct Reboot
    {
        struct Region
        {
            Word base;
            Word protection;
            std::vector<std::uint8_t> bytes;
        };
        std::vector<Region> regions;
        Word launchPage{};
        Word display{};
    };
    Reboot Save(Word display) const;
    void Restore(const Reboot& state);
    bool Transfer(Word address, void* dest, const void* source, Word bytes) const;

  private:
    GuestAudio& audioOutput;
    audio::Ac97 codec;
    std::exception_ptr failure;
    std::array<Word, 1024> network{};
    struct Registers
    {
        Word base;
        std::array<Word, 1024> values{};
    };
    Registers master{ 0 }, fifo{ 0x2000 }, video{ 0x8000 }, graphics{ 0x400000 }, display{ 0x600000 };
    std::chrono::steady_clock::time_point vblank = std::chrono::steady_clock::now();
    bool usbInterrupt{};
    static void Pcm(void* context, Word descriptor) noexcept;
    struct Mapping
    {
        Word size;
        Word protection;
        std::unique_ptr<std::uint8_t[]> physical;
        std::vector<bool> persistent{};
    };
    std::map<Word, Mapping> blocks;
    std::unique_ptr<nv2a::DeviceState> gpu = std::make_unique<nv2a::DeviceState>();
    std::chrono::steady_clock::time_point frame = std::chrono::steady_clock::now();

    Word Allocate(Word base, Word size, Word protection, bool contiguous, Word alignment, Word limit);
    void Release(Word base);
    Word Physical(Word address) const;
};
} // namespace cxbx::portable
