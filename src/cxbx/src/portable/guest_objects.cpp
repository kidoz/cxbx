// SPDX-License-Identifier: MIT
#include "guest_threads.h"

#include <algorithm>

namespace cxbx::portable
{
Word GuestThreads::ObjectType(const Object& object)
{
    switch(object.kind)
    {
        case Object::Thread: return ThreadType;
        case Object::Event: return EventType;
        case Object::Directory: return DirectoryType;
        case Object::Completion: return CompletionType;
        case Object::Mutant: return MutantType;
        case Object::Semaphore: return SemaphoreType;
        case Object::Timer: return TimerType;
        default: return 0;
    }
}

Word GuestThreads::ReferenceObject(const std::shared_ptr<Object>& object, Word type, Word out)
{
    if(type && type != ObjectType(*object))
    {
        return 0xc0000024;
    }
    if(!object->address)
    {
        if(object->kind == Object::Thread)
        {
            object->address = tasks[object->id - 1]->pcr + 4096;
        }
        else
        {
            if(nextObject >= 0x61100000)
            {
                return 0xc000009a;
            }
            object->address = nextObject;
            nextObject += 64;
            if(object->kind == Object::Event)
            {
                object->header = object->address;
                const Word list = object->header + 8;
                Write(object->header, std::array{ 0x40000u + Word(!object->manual), object->count, list, list });
            }
        }
    }
    auto& ref = references[object->address];
    ref.object = object;
    ++ref.count;
    Write(out, object->address);
    return 0;
}

std::shared_ptr<GuestThreads::Object> GuestThreads::FindName(const std::string& name, Word flags)
{
    if(!(flags & 0x40)) // OBJ_CASE_INSENSITIVE
    {
        const auto found = names.find(name);
        return found == names.end() ? nullptr : found->second.lock();
    }
    const auto upper = [](char c)
    { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : int(c); };
    for(const auto& [key, weak] : names)
    {
        if(std::equal(key.begin(), key.end(), name.begin(), name.end(), [&](char a, char b)
                      { return upper(a) == upper(b); }))
        {
            if(auto object = weak.lock())
            {
                return object;
            }
        }
    }
    return {};
}

Word GuestThreads::ReferenceName(const std::string& name, Word out, Word type, Word flags)
{
    const auto object = FindName(name, flags);
    return object ? ReferenceObject(object, type, out) : 0xc0000034;
}

Word GuestThreads::CreateObject(Word ordinal, const Word* args, const std::string& name, Word flags)
{
    if(name.empty() && (ordinal == 188 || (args[1] && Read<Word>(args[1] + 4))))
    {
        return InvalidParameter;
    }
    std::shared_ptr<Object> object;
    switch(ordinal)
    {
        case 188: object = std::make_shared<Object>(Object{ Object::Directory }); break;
        case 189:
        case 194:
            if(args[2] > 1)
            {
                return InvalidParameter;
            }
            object = std::make_shared<Object>(Object{ ordinal == 189 ? Object::Event : Object::Timer,
                                                      Word(ordinal == 189 && (args[3] & 0xff)), 1, !args[2] });
            break;
        case 191: object = std::make_shared<Object>(Object{ Object::Completion }); break;
        case 192: object = std::make_shared<Object>(Object{ Object::Mutant, 1 }); break;
        case 193:
            if(!args[3] || args[3] > INT32_MAX || args[2] > args[3])
            {
                return InvalidParameter;
            }
            object = std::make_shared<Object>(Object{ Object::Semaphore, args[2], args[3] });
            break;
        default: return InvalidParameter;
    }
    bool opened = false;
    if(!name.empty())
    {
        std::erase_if(names, [](const auto& entry)
                      { return entry.second.expired(); });
        if(auto existing = FindName(name, flags))
        {
            if(!(flags & 0x80)) // OBJ_OPENIF
            {
                return 0xc0000035;
            }
            if(existing->kind != object->kind)
            {
                return 0xc0000024;
            }
            object = existing;
            opened = true;
        }
        else
        {
            names[name] = object;
        }
    }
    const auto handle = handles.Insert({ object });
    if(!handle)
    {
        return 0xc000009a;
    }
    Write(args[0], handle);
    if(opened)
    {
        return 0x40000000; // STATUS_OBJECT_NAME_EXISTS
    }
    if(ordinal == 192)
    {
        std::erase_if(mutants, [](const auto& weak)
                      { return weak.expired(); });
        mutants.emplace_back(object);
        if(args[2] & 0xff)
        {
            return Wait({ object }, 0, false);
        }
    }
    return 0;
}

Word GuestThreads::TimerCall(Word ordinal, const Word* args)
{
    auto timer = handles.Pin(args[0]);
    if(!timer || timer->kind != Object::Timer)
    {
        return InvalidHandle;
    }
    if(ordinal == 216)
    {
        if(args[1] || args[3] < 9)
        {
            return 0xc0000004;
        }
        const auto now = kernel::WaitClock::now();
        const auto remaining = timer->due > now ? timer->due - now : kernel::WaitClock::duration::zero();
        Write(args[2], std::chrono::duration_cast<std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>>(remaining).count());
        Write(args[2] + 8, static_cast<std::uint8_t>(timer->count));
        if(args[4])
        {
            Write(args[4], 9u);
        }
        return 0;
    }
    if(ordinal == 229 && (!args[1] || args[5] > INT32_MAX))
    {
        return InvalidParameter;
    }
    const auto previous = args[ordinal == 185 ? 1 : 6];
    if(previous)
    {
        Write(previous, static_cast<std::uint8_t>(timer->count));
    }
    std::erase_if(handleTimers, [&](const auto& item)
                  { return item.expired() || item.lock() == timer; });
    timer->due = {};
    if(ordinal == 229)
    {
        timer->count = 0;
        timer->due = kernel::WaitDeadline(Read<std::int64_t>(args[1]));
        timer->period = args[5];
        timer->routine = args[2];
        timer->context = args[3];
        timer->ownerIndex = active;
        handleTimers.push_back(timer);
    }
    return 0;
}

kernel::Deadline GuestThreads::ExpireHandleTimers(kernel::Deadline now)
{
    auto next = kernel::Deadline::max();
    std::erase_if(handleTimers, [&](const auto& weak)
                  {
        auto timer=weak.lock();
        if(!timer)
        {
            return true;
        }
        if(timer->due<=now)
        {
            timer->count=1;
            Notify();
            auto& owner=*tasks[timer->ownerIndex];
            if(timer->routine && !owner.completion->count)
            {
                const auto ticks=kernel::SystemTicks();
                owner.apcs.push_back({timer->routine,timer->context,static_cast<Word>(ticks),static_cast<Word>(ticks>>32)});
            }
            if(!timer->period)
            {
                timer->due={};
                return true;
            }
            timer->due=now+std::chrono::milliseconds(timer->period);
        }
        next=std::min(next,timer->due);
        return false; });
    return next;
}

Word GuestThreads::CompletionCall(Word ordinal, const Word* args)
{
    auto port = handles.Pin(args[0]);
    if(!port || port->kind != Object::Completion)
    {
        return InvalidHandle;
    }
    if(ordinal == 212)
    {
        if(args[1] || args[3] < 4)
        {
            return 0xc0000004;
        }
        Write(args[2], port->count);
        if(args[4])
        {
            Write(args[4], 4u);
        }
        return 0;
    }
    if(ordinal == 223)
    {
        Current().outputs = { args[1], args[2], args[3] };
        return Wait({ port }, args[4], false);
    }
    port->packets.push_back({ args[1], args[2], args[3], args[4] });
    ++port->count;
    Notify();
    return 0;
}
} // namespace cxbx::portable
