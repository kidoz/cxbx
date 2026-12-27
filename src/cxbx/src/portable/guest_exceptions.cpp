// SPDX-License-Identifier: MIT
#include "guest_threads.h"

#include <array>

namespace cxbx::portable
{
namespace
{
// Offsets in the guest x86 CONTEXT. Host register layout is independent.
constexpr std::array Registers{
    UC_X86_REG_EDI, UC_X86_REG_ESI, UC_X86_REG_EBX, UC_X86_REG_EDX,
    UC_X86_REG_ECX, UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EIP,
    UC_X86_REG_CS, UC_X86_REG_EFLAGS, UC_X86_REG_ESP, UC_X86_REG_SS
};
constexpr Word ContextOffset = 0x50;
constexpr Word IntegerOffset = 0x9c;
constexpr Word RecordBytes = ContextOffset + 0x2cc;
} // namespace

void GuestThreads::PushException(Word code, Word address, Word source)
{
    auto& task = Current();
    if(task.handlers.size() >= 16)
    {
        throw std::runtime_error("Guest exception nesting limit reached");
    }
    const Word record = (Reg(UC_X86_REG_ESP) - RecordBytes) & ~15u;
    const Word context = record + ContextOffset;
    Write(record, std::array<std::uint8_t, RecordBytes>{});
    if(source)
    {
        const auto data = Read<std::array<Word, 20>>(source);
        if(data[4] > 15)
        {
            throw std::runtime_error("Invalid guest exception parameters");
        }
        Write(record, data);
    }
    Write(record, code);
    Write(record + 12, address);
    Write(context, Word{ 0x10007 });
    Write(context + 0x90, Reg(UC_X86_REG_FS));
    Write(context + 0x94, Reg(UC_X86_REG_ES));
    Write(context + 0x98, Reg(UC_X86_REG_DS));
    Word offset = context + IntegerOffset;
    for(const auto reg : Registers)
    {
        Write(offset, reg == UC_X86_REG_EIP ? address : Reg(reg));
        offset += 4;
    }
    task.handlers.push_back({ record, Read<Word>(task.pcr) });
}

void GuestThreads::Raise(Word code, Word address, Word source)
{
    PushException(code, address, source);
    InvokeHandler();
}

void GuestThreads::Unwind(const Word* args)
{
    const auto target = args[0] ? args[0] : UINT32_MAX;
    auto frame = Read<Word>(Current().pcr);
    // Validate the target before calling any cleanup routines.
    for(unsigned depth = 0; frame != target; ++depth)
    {
        if(!frame || frame == UINT32_MAX || depth >= 64)
        {
            throw std::runtime_error("Invalid guest unwind target");
        }
        frame = Read<Word>(frame);
    }
    const auto resume = args[1] ? args[1] : Reg(UC_X86_REG_EIP);
    if(frame == Read<Word>(Current().pcr))
    {
        Set(UC_X86_REG_EIP, resume);
        return;
    }
    const auto source = args[2];
    PushException(source ? Read<Word>(source) : 0xc0000027, Reg(UC_X86_REG_EIP), source);
    auto& handler = Current().handlers.back();
    handler.unwindTarget = target;
    const auto flags = Read<Word>(handler.record + 4);
    Write(handler.record + 4, flags | (args[0] ? 2u : 6u)); // UNWINDING and optional EXIT_UNWIND
    Write(handler.record + ContextOffset + 0xb0, args[3]);
    Write(handler.record + ContextOffset + 0xb8, resume);
    InvokeHandler();
}

void GuestThreads::InvokeHandler()
{
    auto& task = Current();
    auto& handler = task.handlers.back();
    if(!handler.frame || handler.frame == UINT32_MAX || ++handler.depth > 64)
    {
        throw std::runtime_error("Unhandled guest exception at EIP " + std::to_string(Read<Word>(handler.record + 12)));
    }
    const Word esp = handler.record - 20;
    Write(esp, std::array{ HandlerReturn, handler.record, handler.frame, handler.record + ContextOffset, Word{ 0 } });
    Set(UC_X86_REG_ESP, esp);
    Set(UC_X86_REG_EIP, Read<Word>(handler.frame + 4));
}

void GuestThreads::ReturnFromHandler()
{
    auto& task = Current();
    if(task.handlers.empty())
    {
        throw std::runtime_error("Unexpected exception return");
    }
    auto& handler = task.handlers.back();
    if(handler.unwindTarget)
    {
        if(Reg(UC_X86_REG_EAX) != 1)
        {
            throw std::runtime_error("Unsupported guest unwind disposition");
        }
        handler.frame = Read<Word>(handler.frame);
        Write(task.pcr, handler.frame);
        if(handler.frame == *handler.unwindTarget)
        {
            RestoreExceptionContext();
        }
        else
        {
            InvokeHandler();
        }
        return;
    }
    if(Reg(UC_X86_REG_EAX) == 1) // ExceptionContinueSearch
    {
        handler.frame = Read<Word>(handler.frame);
        InvokeHandler();
        return;
    }
    if(Read<Word>(handler.record + 4) & 1)
    {
        throw std::runtime_error("Noncontinuable guest exception");
    }
    if(Reg(UC_X86_REG_EAX) != 0)
    {
        throw std::runtime_error("Unsupported exception disposition");
    }
    RestoreExceptionContext();
}

void GuestThreads::RestoreExceptionContext()
{
    auto& task = Current();
    Word offset = task.handlers.back().record + ContextOffset + IntegerOffset;
    for(const auto reg : Registers)
    {
        if(reg != UC_X86_REG_CS && reg != UC_X86_REG_SS)
        {
            Set(reg, Read<Word>(offset));
        }
        offset += 4;
    }
    task.handlers.pop_back();
}
} // namespace cxbx::portable
