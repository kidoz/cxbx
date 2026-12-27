// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_files.h"
#include <array>
#include <future>
#include <vector>

#include <string>

namespace cxbx::portable
{
class GuestThreads;

// Marshal Xbox file and directory calls without exposing guest pointers
// to the host filesystem or the handle tables.
class GuestIo : public GuestCpu
{
  public:
    GuestIo(uc_engine* engine, GuestFiles& storage, GuestThreads& scheduler)
        : GuestCpu{ engine }, files(storage), threads(scheduler) {}
    static Word DosError(Word status);
    bool Poll(bool wait = false);
    Word Call(Word ordinal, const Word* args);

  private:
    GuestFiles& files;
    GuestThreads& threads;
    struct Request
    {
        std::array<Word, 5> args{};
        std::vector<char> bytes;
        std::vector<Word> addresses;
        Word stride{};
        std::size_t owner{};
        bool write{};
    };
    void Copy(Request& request, Word length);
    // Destroy the future before releasing the worker's byte buffer.
    Request pending;
    std::future<IoResult> transfer;
    std::string String(Word descriptor);
    std::string Name(Word address);
    Word Open(const Word* args, bool create);
    Word Complete(const Word* args, Word status, Word count, std::size_t owner);
    Word Transfer(const Word* args, bool write, bool segmented = false);
};
} // namespace cxbx::portable
