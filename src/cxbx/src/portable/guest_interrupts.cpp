// SPDX-License-Identifier: MIT
#include "guest_threads.h"
#include "core/guest_thread_environment.h"

#include <algorithm>
#include <array>

namespace cxbx::portable
{
Word GuestThreads::InterruptCall(Word ordinal, const Word* args)
{
    const Word object = args[0];
    switch(ordinal)
    {
        case 107: // KDPC
            dpcs.Remove(object);
            Write(object, std::array{ 0x13u, 0u, 0u, args[1], args[2], 0u, 0u });
            return 0;
        case 119:
            if(!Read<Word>(object + 12) || Read<std::uint8_t>(object + 2) || !dpcs.Insert(object))
            {
                return 0;
            }
            Write(object + 2, std::uint8_t{ 1 });
            Write(object + 20, std::array{ args[1], args[2] });
            return 1;
        case 137:
            if(dpcs.Remove(object))
            {
                Write(object + 2, std::uint8_t{ 0 });
                return 1;
            }
            return 0;
        case 109: // KINTERRUPT
        {
            for(auto& slot : interrupts)
            {
                slot.Disconnect(object);
            }
            std::array<Word, 28> data{};
            data[0] = args[1];
            data[1] = args[2];
            data[2] = kernel::BusLevel(args[3]);
            data[3] = args[4] & 0xff;
            data[4] = ((args[6] & 0xff) << 8) | ((args[5] & 0xff) << 16);
            Write(object, data);
            return 0;
        }
        case 98:
        case 100:
        {
            const Word level = Read<Word>(object + 8);
            if(level != 1 && level != 3 && level != 6)
            {
                return 0;
            }
            if(ordinal == 98)
            {
                if(!Read<Word>(object) || !interrupts[level].Connect(object))
                {
                    return 0;
                }
                pending &= ~(1u << level);
            }
            else if(!interrupts[level].Disconnect(object))
            {
                return 0;
            }
            Write(object + 16, static_cast<std::uint8_t>(ordinal == 98));
            return 1;
        }
        default: throw std::runtime_error("Unexpected interrupt export");
    }
}

// Callbacks run on the single translated CPU, including when its last
// thread is asleep. Keep that thread's saved wait and register file intact.
bool GuestThreads::DispatchCallback()
{
    previousIrql = Read<std::uint8_t>(Current().pcr + 0x24);
    const Word stack = Reg(UC_X86_REG_ESP);
    for(Word level = 0; level < interrupts.size(); ++level)
    {
        const auto object = interrupts[level].object;
        if(!object || !(pending & (1u << level)))
        {
            continue;
        }
        const auto irql = Read<std::uint8_t>(object + 12);
        if(irql > previousIrql)
        {
            pending &= ~(1u << level);
            Write(object + 20, Read<Word>(object + 20) + 1);
            Write(Current().pcr + 0x24, irql);
            Write(stack - 12, std::array{ CallbackReturn, object, Read<Word>(object + 4) });
            Set(UC_X86_REG_ESP, stack - 12);
            Set(UC_X86_REG_EIP, Read<Word>(object));
            callback = true;
            return true;
        }
    }
    if(dpcs.Empty() || Read<std::uint8_t>(Current().pcr + kernel::DpcActiveOffset))
    {
        return false;
    }
    if(const Word object = dpcs.Take(previousIrql, executingDpc))
    {
        executingDpc = true;
        Write(object + 2, std::uint8_t{ 0 });
        Write(Current().pcr + 0x24, std::uint8_t{ 2 });
        Write(stack - 20, std::array{ CallbackReturn, object, Read<Word>(object + 16), Read<Word>(object + 20), Read<Word>(object + 24) });
        Set(UC_X86_REG_ESP, stack - 20);
        Set(UC_X86_REG_EIP, Read<Word>(object + 12));
        callback = true;
        return true;
    }
    return false;
}

void GuestThreads::ReturnFromCallback()
{
    if(!callback)
    {
        throw std::runtime_error("Unexpected interrupt return");
    }
    callback = false;
    executingDpc = false;
    Write(Current().pcr + 0x24, previousIrql);
    Check(uc_context_restore(cpu, Current().context.get()));
}
} // namespace cxbx::portable
