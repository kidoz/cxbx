// SPDX-License-Identifier: MIT
#include "guest_threads.h"

#include <array>
#include <thread>

namespace cxbx::portable
{
namespace
{
constexpr Word Gdt = 0x60000000;
constexpr Word StackBase = 0x70000000;
constexpr Word StackBytes = 1024 * 1024;
constexpr Word SlotBytes = 2 * StackBytes;
constexpr Word MaxTasks = 64;
constexpr Word Timeout = 0x102;

std::uint64_t DataSegment(Word base)
{
    // 32-bit, writable, page granularity. x86 splits the base across three fields.
    return 0x00cf93000000ffffULL | (std::uint64_t(base & 0x00ffffff) << 16) |
           (std::uint64_t(base >> 24) << 56);
}

bool Consume(GuestThreads::Object& object)
{
    if(!object.count)
    {
        return false;
    }
    if(!object.manual)
    {
        --object.count;
    }
    return true;
}
} // namespace

GuestThreads::GuestThreads(uc_engine* engine, const GuestImage& loaded) : GuestCpu{ engine }, image(loaded)
{
    Check(uc_mem_map(cpu, Gdt, 4096, UC_PROT_READ));
    Write(Gdt + 8, DataSegment(0));
    const uc_x86_mmr gdtr{ 0, Gdt, 4095, 0 };
    Check(uc_reg_write(cpu, UC_X86_REG_GDTR, &gdtr));
    for(auto reg : { UC_X86_REG_SS, UC_X86_REG_DS, UC_X86_REG_ES })
    {
        Set(reg, 8);
    }
    uc_context* blank{};
    Check(uc_context_alloc(cpu, &blank));
    initial.reset(blank);
    Check(uc_context_save(cpu, blank));
    Write(TimeIncrement, Word{ 10000 });
    UpdateClock(kernel::WaitClock::now());
    if(image.tlsIndex)
    {
        Write(image.tlsIndex, Word{ 0 });
    }
    Create(image.entry, 0, 0, 0);
}

GuestThreads::Task& GuestThreads::Create(Word entry, Word first, Word second, Word tlsSize)
{
    auto task = std::make_unique<Task>();
    const Word slot = static_cast<Word>(tasks.size());
    const Word stack = StackBase + slot * SlotBytes;
    const Word pcr = stack + StackBytes;
    const Word thread = pcr + 4096;
    const Word tls = pcr + 8192 + 12;
    const Word selector = 16 + slot * 8;
    task->pcr = pcr;
    task->completion = std::make_shared<Object>(Object{ Object::Thread, 0, 1, true, slot + 1 });
    Check(uc_mem_map(cpu, stack, StackBytes + 8192 + ((std::max<std::size_t>(tlsSize, image.tls.size()) + 4107) & ~std::size_t(4095)),
                     UC_PROT_READ | UC_PROT_WRITE));
    Write(Gdt + selector, DataSegment(pcr));
    Write(pcr, UINT32_MAX);
    Write(pcr + 8, stack);
    Write(pcr + 0x18, pcr);
    Write(pcr + 0x1c, pcr);
    Write(pcr + 0x20, pcr + 0x28);
    Write(pcr + 0x28, thread);
    Write(thread + 0x12c, slot + 1);
    // Native startup uses an aligned template with a self pointer. With no
    // template, the XAPI startup routine indexes backwards from the block end.
    if(!image.tls.empty())
    {
        Check(uc_mem_write(cpu, tls, image.tls.data(), image.tls.size()));
        Write(tls, tls);
        Write(pcr + 4, tls);
        Write(thread + 0x28, tls);
    }
    else if(tlsSize)
    {
        Write(pcr + 4, tls + tlsSize);
        Write(thread + 0x28, tls);
    }
    const Word esp = pcr - 16;
    Write(esp, std::array{ ThreadReturn, first, second });
    uc_context* saved{};
    Check(uc_context_alloc(cpu, &saved));
    task->context.reset(saved);
    if(slot)
    {
        Check(uc_context_save(cpu, Current().context.get()));
        Check(uc_context_restore(cpu, initial.get()));
    }
    Set(UC_X86_REG_FS, selector);
    Set(UC_X86_REG_ESP, esp);
    Set(UC_X86_REG_EIP, entry);
    Check(uc_context_save(cpu, saved));
    if(slot)
    {
        Check(uc_context_restore(cpu, Current().context.get()));
    }
    tasks.push_back(std::move(task));
    return *tasks.back();
}

Word GuestThreads::CreateThread(const Word* args, bool extended)
{
    const Word entry = args[extended ? 9 : 2];
    const Word tlsSize = extended ? args[3] : 0;
    if(!entry || !args[0] || tlsSize > GuestImage::MaxTls || (extended && args[2] > StackBytes))
    {
        return InvalidParameter;
    }
    if(tasks.size() >= MaxTasks)
    {
        return 0xc000009a;
    }
    auto& task = Create(entry, args[extended ? 5 : 3], extended ? args[6] : 0, tlsSize);
    task.suspended = (args[extended ? 7 : 4] & 0xff) != 0;
    Write(args[0], handles.Insert({ task.completion }));
    if(extended && args[4])
    {
        Write(args[4], task.completion->id);
    }
    return 0;
}

void GuestThreads::Terminate()
{
    Current().completion->count = 1;
    Current().waiting.reset();
}

void GuestThreads::UpdateClock(kernel::Deadline now)
{
    const auto ticks = clock.InterruptTime(now);
    Write(TickCount, static_cast<Word>(ticks / 10000));
    Write(InterruptTime, ticks);
    Write(SystemTime, kernel::SystemTicks());
}

void GuestThreads::Schedule(kernel::Deadline limit)
{
    Check(uc_context_save(cpu, Current().context.get()));
    for(;;)
    {
        const auto now = kernel::WaitClock::now();
        if(now >= limit)
        {
            throw std::runtime_error("Guest execution timed out");
        }
        auto next = kernel::Deadline::max();
        for(std::size_t n = 1; n <= tasks.size(); ++n)
        {
            const auto index = (active + n) % tasks.size();
            auto& task = *tasks[index];
            if(task.completion->count || task.suspended)
            {
                continue;
            }
            const bool signalled = task.waiting && Consume(*task.waiting);
            if(!signalled && now < task.wake)
            {
                next = std::min(next, task.wake);
                continue;
            }
            active = index;
            Check(uc_context_restore(cpu, task.context.get()));
            if(task.waiting)
            {
                Set(UC_X86_REG_EAX, signalled ? 0 : Timeout);
                task.waiting.reset();
            }
            task.wake = {};
            UpdateClock(now);
            return;
        }
        if(next == kernel::Deadline::max())
        {
            throw std::runtime_error("No runnable guest threads or pending deadlines");
        }
        std::this_thread::sleep_until(std::min(next, limit));
    }
}

Word GuestThreads::Wait(Word handle, Word timeout)
{
    auto object = handles.Pin(handle);
    if(!object)
    {
        return InvalidHandle;
    }
    if(Consume(*object))
    {
        return 0;
    }
    const auto deadline = timeout ? kernel::WaitDeadline(Read<std::int64_t>(timeout)) : kernel::Deadline::max();
    if(deadline <= kernel::WaitClock::now())
    {
        return Timeout;
    }
    Current().waiting = std::move(object);
    Current().wake = deadline;
    return 0;
}

Word GuestThreads::Call(Word ordinal, const Word* args)
{
    switch(ordinal)
    {
        case 99:
            Current().wake = kernel::WaitDeadline(Read<std::int64_t>(args[2]));
            return 0;
        case 103: return Read<std::uint8_t>(Current().pcr + 0x24);
        case 104: return Read<Word>(Current().pcr + 0x28);
        case 125:
        case 126:
        case 127:
        {
            const auto ticks = ordinal == 125 ? clock.InterruptTime() : ordinal == 126 ? clock.Counter()
                                                                                       : kernel::GuestClock::Frequency;
            Set(UC_X86_REG_EDX, static_cast<Word>(ticks >> 32));
            return static_cast<Word>(ticks);
        }
        case 128:
            Write(args[0], kernel::SystemTicks());
            return 0;
        case 151:
            Current().wake = kernel::WaitClock::now() + std::chrono::microseconds(args[0]);
            return 0;
        case 189:
        case 193:
        {
            if(args[1])
            {
                return Unsupported;
            }
            const bool event = ordinal == 189;
            if(event ? args[2] > 1 : (!args[3] || args[3] > INT32_MAX || args[2] > args[3]))
            {
                return InvalidParameter;
            }
            const Object object{ event ? Object::Event : Object::Semaphore,
                                 event ? Word((args[3] & 0xff) != 0) : args[2],
                                 event ? 1 : args[3], event && !args[2] };
            Write(args[0], handles.Insert({ std::make_shared<Object>(object) }));
            return 0;
        }
        case 186:
        case 222:
        case 225:
        {
            auto object = handles.Pin(args[0]);
            const bool semaphore = ordinal == 222;
            if(!object || object->kind != (semaphore ? Object::Semaphore : Object::Event))
            {
                return InvalidHandle;
            }
            if(semaphore && (!args[1] || args[1] > INT32_MAX))
            {
                return InvalidParameter;
            }
            if(semaphore && args[1] > object->maximum - object->count)
            {
                return 0xc0000047;
            }
            const auto previous = args[semaphore ? 2 : 1];
            if(ordinal != 186 && previous)
            {
                Write(previous, object->count);
            }
            object->count = semaphore ? object->count + args[1] : Word(ordinal == 225);
            return 0;
        }
        case 224:
        case 231:
        {
            auto object = handles.Pin(args[0]);
            if(!object || object->kind != Object::Thread || object->count)
            {
                return InvalidHandle;
            }
            auto& count = tasks[object->id - 1]->suspended;
            if(ordinal == 231 && count == 127)
            {
                return 0xc000004a;
            }
            if(args[1])
            {
                Write(args[1], count);
            }
            if(ordinal == 231)
            {
                ++count;
            }
            else if(count)
            {
                --count;
            }
            return 0;
        }
        case 233: return Wait(args[0], args[2]);
        case 234: return Wait(args[0], args[3]);
        case 238: return 0;
        case 254: return CreateThread(args, false);
        case 255: return CreateThread(args, true);
        case 258: Terminate(); return 0;
        default: throw std::runtime_error("Unexpected kernel call");
    }
}
} // namespace cxbx::portable
