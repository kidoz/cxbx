// SPDX-License-Identifier: MIT
#pragma once

#include "core/guest_thread_environment.h"
#include "guest_cpu.h"
#include "guest_dispatcher.h"
#include "guest_interrupt.h"
#include "guest_handle_table.h"
#include "guest_image.h"

#include <array>
#include <deque>
#include <map>
#include <string>
#include <optional>
#include <memory>
#include <vector>

namespace cxbx::portable
{
class GuestMemory;
class GuestIo;
// A single translated CPU time-slices guest threads. No host thread blocks on
// a guest object, so other guests can still signal it or close its last handle.
class GuestThreads : public GuestCpu
{
  public:
    GuestThreads(uc_engine* engine, const GuestImage& image);
    void Schedule(kernel::Deadline limit, GuestMemory& memory, GuestIo& io);
    void ReturnFromCallback();
    void ReturnFromSynchronization();
    void Terminate();
    void StartTlsCallbacks(Word reason, Word continuation);
    Word LiveCount() const;
    Word CreateObject(Word ordinal, const Word* args, const std::string& name, Word flags);
    Word ReferenceName(const std::string& name, Word out, Word type, Word flags);
    std::size_t ActiveIndex() const { return active; }
    void QueueIo(std::size_t owner, Word routine, Word context, Word status);
    void FinishIo() { Current().inIo = false; }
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
            Timer,
            Directory,
            Completion,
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
        Word address{};
        std::deque<std::array<Word, 4>> packets{};
        kernel::Deadline due{};
        Word period{};
        Word routine{};
        Word context{};
        std::size_t ownerIndex{};
    };
    kernel::GuestHandleTable<Object, 0x10000000, 0x20000000> handles;

  private:
    using Context = std::unique_ptr<uc_context, decltype(&uc_context_free)>;
    struct Task
    {
        Context context{ nullptr, uc_context_free };
        // A KFLOATING_SAVE is a guest token. Keep the wide register values
        // out of the guest's small save area and local to its owning thread.
        struct FloatingState
        {
            std::array<Word, 4> controls{};
            std::array<std::array<std::uint8_t, 16>, 8> fp{}, xmm{};
        };
        std::map<Word, FloatingState> floating;
        Word pcr{};
        Word suspended{};
        std::shared_ptr<Object> completion;
        std::vector<std::shared_ptr<Object>> waiting;
        std::optional<Word> waitResult;
        bool all{};
        std::array<Word, 3> outputs{};
        Word priority{};
        struct Apc
        {
            Word routine, first, second, third;
        };
        std::deque<Apc> apcs, io;
        bool inIo{};
        bool alertable{};
        kernel::Deadline wake{};
        bool detaching{};
        struct Handler
        {
            Word record;
            Word frame;
            unsigned depth{};
            std::optional<Word> unwindTarget{};
        };
        std::vector<Handler> handlers;
    };
    const GuestImage& image;
    Word FloatingPoint(Word address, bool save);
    std::vector<std::uint8_t> synchronizedIrql;
    bool callback{};
    std::uint8_t previousIrql{};
    bool executingDpc{};
    kernel::TimerQueue<Word, Word> timers;
    kernel::Deadline ExpireTimers(kernel::Deadline now);
    kernel::DpcQueue<Word> dpcs;
    std::array<kernel::InterruptSlot<Word>, kernel::InterruptSlots> interrupts{};
    Word pending{};
    bool DispatchCallback();
    Word InterruptCall(Word ordinal, const Word* args);
    Context initial{ nullptr, uc_context_free };
    std::vector<std::unique_ptr<Task>> tasks;
    std::size_t active{};
    kernel::GuestClock clock;
    void UpdateClock(kernel::Deadline now);

    Task& Current() { return *tasks[active]; }
    Task& Create(kernel::GuestThreadStart start);
    Word CreateThread(const Word* args, bool extended);
    std::map<Word, std::shared_ptr<Object>> criticalSections;
    std::map<Word, std::shared_ptr<Object>> dispatcher;
    struct Reference
    {
        std::shared_ptr<Object> object;
        Word count{};
    };
    Word nextObject = 0x61000000;
    std::map<Word, Reference> references;
    std::map<std::string, std::weak_ptr<Object>> names;
    std::vector<std::weak_ptr<Object>> handleTimers;
    std::shared_ptr<Object> FindName(const std::string& name, Word flags);
    static Word ObjectType(const Object& object);
    Word TimerCall(Word ordinal, const Word* args);
    Word CompletionCall(Word ordinal, const Word* args);
    kernel::Deadline ExpireHandleTimers(kernel::Deadline now);
    Word ReferenceObject(const std::shared_ptr<Object>& object, Word type, Word out);
    std::vector<std::weak_ptr<Object>> mutants;
    Word Wait(std::vector<std::shared_ptr<Object>> objects, Word timeout, bool all);
    std::optional<Word> TryWait(Task& task);
    void Notify();
    Word Critical(Word ordinal, Word address);
    void SyncLock(const Object& object);
    Word Release(Object& object, Word previous);
    void PushException(Word code, Word address, Word source);
    void Unwind(const Word* args);
    void RestoreExceptionContext();
    void InvokeHandler();
};
} // namespace cxbx::portable
