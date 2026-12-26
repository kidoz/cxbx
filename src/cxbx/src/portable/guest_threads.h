// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_dispatcher.h"
#include "guest_handle_table.h"
#include "guest_image.h"

#include <memory>
#include <vector>

namespace cxbx::portable
{
// A single translated CPU time-slices guest threads. No host thread blocks on
// a guest object, so other guests can still signal it or close its last handle.
class GuestThreads : public GuestCpu
{
  public:
    GuestThreads(uc_engine* engine, const GuestImage& image);
    void Schedule(kernel::Deadline limit);
    void Terminate();
    void Raise(Word code, Word address);
    void ReturnFromHandler();
    Word Call(Word ordinal, const Word* args);

    struct Object
    {
        enum Kind
        {
            Event,
            Semaphore,
            Thread
        } kind;
        Word count{};
        Word maximum{};
        bool manual{};
        Word id{};
    };
    kernel::GuestHandleTable<Object, 0x10000000, 0x20000000> handles;

  private:
    using Context = std::unique_ptr<uc_context, decltype(&uc_context_free)>;
    struct Task
    {
        Context context{ nullptr, uc_context_free };
        Word pcr{};
        Word suspended{};
        std::shared_ptr<Object> completion;
        std::shared_ptr<Object> waiting;
        kernel::Deadline wake{};
        Word exception{};
        Word frame{};
        unsigned depth{};
    };
    const GuestImage& image;
    Context initial{ nullptr, uc_context_free };
    std::vector<std::unique_ptr<Task>> tasks;
    std::size_t active{};
    kernel::GuestClock clock;
    void UpdateClock(kernel::Deadline now);

    Task& Current() { return *tasks[active]; }
    Task& Create(Word entry, Word first, Word second, Word tlsSize);
    Word CreateThread(const Word* args, bool extended);
    Word Wait(Word handle, Word timeout);
    void InvokeHandler();
};
} // namespace cxbx::portable
