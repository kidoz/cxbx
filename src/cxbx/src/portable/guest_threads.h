// SPDX-License-Identifier: MIT
#pragma once

#include "guest_cpu.h"
#include "guest_dispatcher.h"
#include "guest_handle_table.h"
#include "guest_image.h"

#include <deque>
#include <map>
#include <optional>
#include <memory>
#include <vector>

namespace cxbx::portable
{
class GuestMemory;
// A single translated CPU time-slices guest threads. No host thread blocks on
// a guest object, so other guests can still signal it or close its last handle.
class GuestThreads : public GuestCpu
{
  public:
    GuestThreads(uc_engine* engine, const GuestImage& image);
    void Schedule(kernel::Deadline limit, GuestMemory& memory);
    void ReturnFromCallback();
    void Terminate();
    Word DuplicateCurrent() { return handles.Insert({ Current().completion }); }
    void Raise(Word code, Word address, Word source = 0);
    void ReturnFromHandler();
    Word Call(Word ordinal, const Word* args);

    struct Object
    {
        enum Kind
        {
            Event,
            Semaphore,
            Mutant,
            Thread
        } kind;
        Word count{};
        Word maximum{};
        bool manual{};
        Word id{};
        Word owner{};
        Word recursion{};
        Word critical{};
        Word header{};
        bool abandoned{};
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
        std::vector<std::shared_ptr<Object>> waiting;
        std::optional<Word> waitResult;
        bool all{};
        Word priority{};
        struct Apc
        {
            Word routine, first, second, third;
        };
        std::deque<Apc> apcs;
        bool alertable{};
        kernel::Deadline wake{};
        Word exception{};
        Word frame{};
        unsigned depth{};
    };
    const GuestImage& image;
    bool callback{};
    std::uint8_t previousIrql{};
    std::deque<Word> dpcs;
    std::map<Word, Word> interrupts;
    Word pending{};
    bool DispatchCallback();
    Word InterruptCall(Word ordinal, const Word* args);
    Context initial{ nullptr, uc_context_free };
    std::vector<std::unique_ptr<Task>> tasks;
    std::size_t active{};
    kernel::GuestClock clock;
    void UpdateClock(kernel::Deadline now);

    Task& Current() { return *tasks[active]; }
    Task& Create(Word entry, Word first, Word second, Word tlsSize);
    Word CreateThread(const Word* args, bool extended);
    std::map<Word, std::shared_ptr<Object>> criticalSections;
    std::map<Word, std::shared_ptr<Object>> dispatcher;
    std::map<Word, Word> references;
    std::vector<std::weak_ptr<Object>> mutants;
    Word Wait(std::vector<std::shared_ptr<Object>> objects, Word timeout, bool all);
    std::optional<Word> TryWait(Task& task);
    void Notify();
    Word Critical(Word ordinal, Word address);
    void SyncLock(const Object& object);
    Word Release(Object& object, Word previous);
    void InvokeHandler();
};
} // namespace cxbx::portable
