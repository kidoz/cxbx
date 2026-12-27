// SPDX-License-Identifier: MIT
#include "guest_threads.h"
#include "guest_memory.h"

#include <algorithm>
#include <array>
#include <utility>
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
    // Extended thread startup indexes backwards from the end of its
    // requested TLS block. Direct entry uses index zero and a self pointer.
    if(!image.tls.empty())
    {
        Check(uc_mem_write(cpu, tls, image.tls.data(), image.tls.size()));
        Write(tls, tls);
        Write(pcr + 4, tls + tlsSize);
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
    Current().waiting.clear();
    for(auto& weak : mutants)
    {
        if(auto object = weak.lock(); object && object->owner == Current().pcr + 4096)
        {
            object->owner = 0;
            object->recursion = 0;
            object->abandoned = true;
            object->count = 1;
        }
    }
    Notify();
}

void GuestThreads::UpdateClock(kernel::Deadline now)
{
    const auto ticks = clock.InterruptTime(now);
    Write(TickCount, static_cast<Word>(ticks / 10000));
    Write(InterruptTime, ticks);
    Write(SystemTime, kernel::SystemTicks());
}

void GuestThreads::Schedule(kernel::Deadline limit, GuestMemory& memory)
{
    if(callback)
    {
        if(kernel::WaitClock::now() >= limit)
        {
            throw std::runtime_error("Guest callback timed out");
        }
        return;
    }
    Check(uc_context_save(cpu, Current().context.get()));
    for(;;)
    {
        const auto now = kernel::WaitClock::now();
        if(now >= limit)
        {
            throw std::runtime_error("Guest execution timed out");
        }
        pending |= memory.Tick();
        if(DispatchCallback())
        {
            UpdateClock(now);
            return;
        }
        auto next = interrupts.empty() ? kernel::Deadline::max() : now + std::chrono::milliseconds(1);
        for(std::size_t n = 1; n <= tasks.size(); ++n)
        {
            const auto index = (active + n) % tasks.size();
            auto& task = *tasks[index];
            if(task.completion->count || task.suspended)
            {
                continue;
            }
            const bool deliver = task.alertable && !task.apcs.empty();
            if(!deliver && now < task.wake)
            {
                next = std::min(next, task.wake);
                continue;
            }
            active = index;
            Check(uc_context_restore(cpu, task.context.get()));
            if(!task.waiting.empty() || task.waitResult)
            {
                Set(UC_X86_REG_EAX, task.waitResult.value_or(Timeout));
                task.waiting.clear();
                task.waitResult.reset();
            }
            task.wake = {};
            task.alertable = false;
            if(deliver)
            {
                const auto apc = task.apcs.front();
                task.apcs.pop_front();
                // The stdcall return removes three arguments. Keep the
                // interrupted caller's return address below them on the
                // guest stack so nested alertable delays remain independent.
                const Word stack = Reg(UC_X86_REG_ESP) - 20;
                Write(stack, std::array{ ApcReturn, apc.first, apc.second, apc.third, Reg(UC_X86_REG_EIP) });
                Set(UC_X86_REG_ESP, stack);
                Set(UC_X86_REG_EIP, apc.routine);
            }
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

void GuestThreads::SyncLock(const Object& object)
{
    if(object.critical)
    {
        Write(object.critical + 16, std::array{ object.recursion - 1, object.recursion, object.owner });
    }
}

std::optional<Word> GuestThreads::TryWait(Task& task)
{
    const Word thread = task.pcr + 4096;
    auto ready = [&](const auto& object)
    {
        return object->count != 0 || object->owner == thread;
    };
    auto& set = task.waiting;
    if(task.all && !std::all_of(set.begin(), set.end(), ready))
    {
        return {};
    }
    Word result = 0;
    for(Word i = 0; i < set.size(); ++i)
    {
        auto& object = *set[i];
        if(!ready(set[i]))
        {
            continue;
        }
        if(object.kind == Object::Mutant)
        {
            if(object.abandoned)
            {
                result = 0x80;
                object.abandoned = false;
            }
            object.owner = thread;
            ++object.recursion;
            object.count = 0;
            SyncLock(object);
        }
        else if(!object.manual)
        {
            --object.count;
            if(object.header)
            {
                Write(object.header + 4, object.count);
            }
        }
        if(!task.all)
        {
            return result + i;
        }
    }
    return task.all ? std::optional<Word>(result) : std::nullopt;
}

Word GuestThreads::Wait(std::vector<std::shared_ptr<Object>> objects, Word timeout, bool all)
{
    auto& task = Current();
    task.waiting = std::move(objects);
    task.all = all;
    if(auto index = TryWait(task))
    {
        task.waiting.clear();
        return *index;
    }
    task.wake = timeout ? kernel::WaitDeadline(Read<std::int64_t>(timeout)) : kernel::Deadline::max();
    if(task.wake <= kernel::WaitClock::now())
    {
        task.waiting.clear();
        task.wake = {};
        return Timeout;
    }
    return 0;
}

void GuestThreads::Notify()
{
    const auto now = kernel::WaitClock::now();
    for(auto& task : tasks)
    {
        if(task->waiting.empty())
        {
            continue;
        }
        auto result = now >= task->wake ? std::optional<Word>(Timeout) : TryWait(*task);
        if(result)
        {
            task->waitResult = *result;
            task->waiting.clear();
            task->wake = {};
        }
    }
}

Word GuestThreads::Release(Object& object, Word previous)
{
    if(object.kind != Object::Mutant || object.owner != Current().pcr + 4096)
    {
        return 0xc0000046;
    }
    if(previous)
    {
        Write(previous, 1u - object.recursion);
    }
    if(--object.recursion == 0)
    {
        object.owner = 0;
        object.count = 1;
    }
    SyncLock(object);
    Notify();
    return 0;
}

Word GuestThreads::Critical(Word ordinal, Word address)
{
    auto& lock = criticalSections[address];
    if(ordinal == 291 || !lock)
    {
        lock = std::make_shared<Object>(Object{ Object::Mutant, 1 });
        lock->critical = address;
        Write(address, std::array{ 0x00040001u, 0u, address + 8, address + 8 });
        SyncLock(*lock);
    }
    if(ordinal == 291)
    {
        return 0;
    }
    if(ordinal == 294)
    {
        return Release(*lock, 0);
    }
    if(ordinal == 306 && lock->owner && lock->owner != Current().pcr + 4096)
    {
        return 0;
    }
    Wait({ lock }, 0, false);
    return ordinal == 306;
}

Word GuestThreads::Call(Word ordinal, const Word* args)
{
    switch(ordinal)
    {
        case 98:
        case 100:
        case 107:
        case 109:
        case 119:
        case 137: return InterruptCall(ordinal, args);
        case 206:
        {
            const auto thread = args[0] == 0xfffffffe ? Current().completion : handles.Pin(args[0]);
            if(!thread || thread->kind != Object::Thread || thread->count)
            {
                return InvalidHandle;
            }
            if(!args[1])
            {
                return InvalidParameter;
            }
            tasks[thread->id - 1]->apcs.push_back({ args[1], args[2], args[3], args[4] });
            return 0;
        }
        case 99:
            Current().alertable = (args[0] & 0xff) == 1 && (args[1] & 0xff);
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
        case 108:
        case 112:
        {
            const bool event = ordinal == 108;
            auto object = std::make_shared<Object>(Object{ event ? Object::Event : Object::Semaphore, event ? Word((args[2] & 0xff) != 0) : args[1], event ? 1 : args[2], event && !args[1] });
            object->header = args[0];
            Write(args[0], std::array{ event ? 0x40000u | (args[1] & 1) : 0x50005u, object->count, args[0] + 8, args[0] + 8 });
            if(!event)
            {
                Write(args[0] + 16, args[2]);
            }
            dispatcher[args[0]] = std::move(object);
            return 0;
        }
        case 132:
        case 138:
        case 145:
        {
            const auto found = dispatcher.find(args[0]);
            if(found == dispatcher.end() || found->second->kind != (ordinal == 132 ? Object::Semaphore : Object::Event))
            {
                return InvalidParameter;
            }
            auto& object = *found->second;
            const Word previous = object.count;
            if(ordinal == 132 && args[2] > object.maximum - previous)
            {
                return 0xc0000047;
            }
            object.count = ordinal == 132 ? previous + args[2] : Word(ordinal == 145);
            Write(args[0] + 4, object.count);
            Notify();
            return previous;
        }
        case 230:
        {
            auto signal = handles.Pin(args[0]);
            auto target = handles.Pin(args[1]);
            if(!signal || !target || signal->kind == Object::Thread)
            {
                return InvalidHandle;
            }
            if(signal->kind == Object::Mutant)
            {
                if(const auto status = Release(*signal, 0))
                {
                    return status;
                }
            }
            else
            {
                if(signal->kind == Object::Semaphore && signal->count == signal->maximum)
                {
                    return 0xc0000047;
                }
                signal->count = signal->kind == Object::Event ? 1 : signal->count + 1;
                Notify();
            }
            return Wait({ target }, args[4], false);
        }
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
        case 205:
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
            object->count = semaphore ? object->count + args[1] : Word(ordinal != 186);
            Notify();
            if(ordinal == 205)
            {
                object->count = 0;
            }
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
        case 124:
        case 143:
            for(const auto& task : tasks)
            {
                if(task->pcr + 4096 == args[0])
                {
                    return ordinal == 124 ? task->priority : std::exchange(task->priority, args[1]);
                }
            }
            return 0;
        case 192:
        {
            if(args[1])
            {
                return Unsupported;
            }
            auto mutant = std::make_shared<Object>(Object{ Object::Mutant, 1 });
            std::erase_if(mutants, [](const auto& item)
                          { return item.expired(); });
            mutants.emplace_back(mutant);
            Write(args[0], handles.Insert({ mutant }));
            if(args[2] & 0xff)
            {
                return Wait({ mutant }, 0, false);
            }
            return 0;
        }
        case 221:
        {
            const auto object = handles.Pin(args[0]);
            return object ? Release(*object, args[1]) : InvalidHandle;
        }
        case 246:
        {
            const auto object = args[0] == 0xfffffffe ? Current().completion : handles.Pin(args[0]);
            if(!object)
            {
                return InvalidHandle;
            }
            if(args[1] && (args[1] != ThreadType || object->kind != Object::Thread))
            {
                return 0xc0000024;
            }
            if(object->kind != Object::Thread)
            {
                return Unsupported;
            }
            const auto address = tasks[object->id - 1]->pcr + 4096;
            ++references[address];
            Write(args[2], address);
            return 0;
        }
        case 250:
        {
            auto it = references.find(Reg(UC_X86_REG_ECX));
            if(it != references.end() && !--it->second)
            {
                references.erase(it);
            }
            return 0;
        }
        case 277:
        case 291:
        case 294:
        case 306: return Critical(ordinal, args[0]);
        case 158:
        case 159:
        case 233:
        case 234:
        case 235:
        {
            const bool multiple = ordinal == 235 || ordinal == 158;
            const Word count = multiple ? args[0] : 1;
            if(!count || count > 64 || (multiple && args[2] > 1))
            {
                return InvalidParameter;
            }
            const bool all = multiple && args[2] == 0;
            std::vector<std::shared_ptr<Object>> objects;
            for(Word i = 0; i < count; ++i)
            {
                const auto handle = multiple ? Read<Word>(args[1] + i * 4) : args[0];
                std::shared_ptr<Object> object;
                if(ordinal == 158 || ordinal == 159)
                {
                    const auto it = dispatcher.find(handle);
                    if(it != dispatcher.end())
                    {
                        object = it->second;
                    }
                }
                else
                {
                    object = handles.Pin(handle);
                }
                if(!object)
                {
                    return InvalidHandle;
                }
                if(all && std::find(objects.begin(), objects.end(), object) != objects.end())
                {
                    return InvalidParameter;
                }
                objects.push_back(std::move(object));
            }
            // Timeout follows the mode, alert and reason fields in
            // different positions for each Ke and Nt signature.
            unsigned timeout = 2;
            switch(ordinal)
            {
                case 158: timeout = 6; break;
                case 159: timeout = 4; break;
                case 234: timeout = 3; break;
                case 235: timeout = 5; break;
                default: break;
            }
            return Wait(std::move(objects), args[timeout], all);
        }
        case 238: return 0;
        case 254: return CreateThread(args, false);
        case 255: return CreateThread(args, true);
        case 258: Terminate(); return 0;
        default: throw std::runtime_error("Unexpected kernel call");
    }
}
} // namespace cxbx::portable
