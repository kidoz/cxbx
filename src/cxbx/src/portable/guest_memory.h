// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_image.h"
#include "guest_audio.h"
#include "core/ac97.h"
#include <exception>
#include "guest_gpu.h"

#include <chrono>
#include <map>
#include <span>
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
    bool HasPushbuffer() const { return gpu->submitted; }
    std::optional<Word> TakeScanout();
    void SubmitKelvin(Word method, Word value) { gpu->SubmitKelvin(method, value); }
    void Display(Word address) { gpu->scanout = address; }
    struct Allocation
    {
        Word base{};
        std::span<std::uint8_t> bytes;
    };
    Allocation PhysicalBlock(Word address) const;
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
    std::vector<Word> apu = std::vector<Word>(0x80000 / 4);
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    bool usbInterrupt{};
    static void Pcm(void* context, Word descriptor) noexcept;
    struct Mapping
    {
        Word size;
        Word protection;
        std::unique_ptr<std::uint8_t[]> physical;
        std::vector<bool> persistent{};
        std::vector<Word> protections{};
        bool stack{};
        Word poolBytes{};
    };
    std::map<Word, Mapping> blocks;
    std::unique_ptr<GuestGpu> gpu;
    std::chrono::steady_clock::time_point frame = std::chrono::steady_clock::now();

    Word nextSystem = 0xd0000000;
    Word instance{};
    struct Pin
    {
        Word page{};
        Word count{};
    };
    std::map<Word, Pin> pinned;
    void LockPages(Word address, Word size, bool unlock);
    enum class Operation
    {
        Protect,
        Commit,
        Decommit
    };
    Word Protect(Word address, Word size, Word protection, Word previous, Operation operation = Operation::Protect);
    Word Allocate(Word base, Word size, Word protection, bool contiguous, Word alignment, Word limit);
    void Release(Word base);
    Word Physical(Word address) const;
};
} // namespace cxbx::portable
