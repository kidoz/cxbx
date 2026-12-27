// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"

#include <string>

namespace cxbx::portable
{
class GuestFiles;
class GuestThreads;

// Marshal Xbox file and directory calls without exposing guest pointers
// to the host filesystem or the handle tables.
class GuestIo : public GuestCpu
{
  public:
    GuestIo(uc_engine* engine, GuestFiles& storage, GuestThreads& scheduler)
        : GuestCpu{ engine }, files(storage), threads(scheduler) {}
    Word Call(Word ordinal, const Word* args);

  private:
    GuestFiles& files;
    GuestThreads& threads;
    std::string String(Word descriptor);
    std::string Name(Word address);
    Word Open(const Word* args, bool create);
    Word Transfer(const Word* args, bool write);
};
} // namespace cxbx::portable
