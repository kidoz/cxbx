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

void GuestThreads::Raise(Word code, Word address, Word source)
{
    auto& task = Current();
    if(task.exception)
    {
        throw std::runtime_error("Nested guest exception");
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
    task.exception = record;
    task.frame = Read<Word>(task.pcr);
    task.depth = 0;
    InvokeHandler();
}

void GuestThreads::InvokeHandler()
{
    auto& task = Current();
    if(!task.frame || task.frame == UINT32_MAX || ++task.depth > 64)
    {
        throw std::runtime_error("Unhandled guest exception at EIP " + std::to_string(Read<Word>(task.exception + 12)));
    }
    const Word esp = task.exception - 20;
    Write(esp, std::array{ HandlerReturn, task.exception, task.frame, task.exception + ContextOffset, Word{ 0 } });
    Set(UC_X86_REG_ESP, esp);
    Set(UC_X86_REG_EIP, Read<Word>(task.frame + 4));
}

void GuestThreads::ReturnFromHandler()
{
    auto& task = Current();
    if(!task.exception)
    {
        throw std::runtime_error("Unexpected exception return");
    }
    if(Reg(UC_X86_REG_EAX) == 1) // ExceptionContinueSearch
    {
        task.frame = Read<Word>(task.frame);
        InvokeHandler();
        return;
    }
    if(Read<Word>(task.exception + 4) & 1)
    {
        throw std::runtime_error("Noncontinuable guest exception");
    }
    if(Reg(UC_X86_REG_EAX) != 0)
    {
        throw std::runtime_error("Unsupported exception disposition");
    }
    Word offset = task.exception + ContextOffset + IntegerOffset;
    for(const auto reg : Registers)
    {
        if(reg != UC_X86_REG_CS && reg != UC_X86_REG_SS)
        {
            Set(reg, Read<Word>(offset));
        }
        offset += 4;
    }
    task.exception = 0;
}
} // namespace cxbx::portable
