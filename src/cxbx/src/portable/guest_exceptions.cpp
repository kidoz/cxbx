// SPDX-License-Identifier: MIT
#include "guest_threads.h"
#include "core/x86_exception.h"

#include <array>

namespace cxbx::portable
{
namespace
{
// Only integer and control fields are shared with the native adapter.
constexpr Word ContextOffset = sizeof(X86ExceptionRecord);
constexpr Word IntegerOffset = X86ThreadContext::Offset;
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
    auto exception = source ? Read<X86ExceptionRecord>(source) : X86ExceptionRecord{};
    if(exception.count > exception.information.size())
    {
        throw std::runtime_error("Invalid guest exception parameters");
    }
    exception.code = code;
    exception.address = address;
    Write(record, exception);
    Write(context, Word{ 0x10007 });
    Write(context + 0x90, Reg(UC_X86_REG_FS));
    Write(context + 0x94, Reg(UC_X86_REG_ES));
    Write(context + 0x98, Reg(UC_X86_REG_DS));
    const X86ThreadContext registers{
        Reg(UC_X86_REG_EDI), Reg(UC_X86_REG_ESI), Reg(UC_X86_REG_EBX), Reg(UC_X86_REG_EDX),
        Reg(UC_X86_REG_ECX), Reg(UC_X86_REG_EAX), Reg(UC_X86_REG_EBP), address,
        Reg(UC_X86_REG_CS), Reg(UC_X86_REG_EFLAGS), Reg(UC_X86_REG_ESP), Reg(UC_X86_REG_SS)
    };
    Write(context + IntegerOffset, registers);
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
    const auto flags = Read<Word>(handler.record + offsetof(X86ExceptionRecord, flags));
    Write(handler.record + offsetof(X86ExceptionRecord, flags), flags | (args[0] ? 2u : 6u)); // UNWINDING and optional EXIT_UNWIND
    Write(handler.record + ContextOffset + IntegerOffset + offsetof(X86ThreadContext, Eax), args[3]);
    Write(handler.record + ContextOffset + IntegerOffset + offsetof(X86ThreadContext, Eip), resume);
    InvokeHandler();
}

void GuestThreads::InvokeHandler()
{
    auto& task = Current();
    auto& handler = task.handlers.back();
    if(!handler.frame || handler.frame == UINT32_MAX || ++handler.depth > 64)
    {
        throw std::runtime_error("Unhandled guest exception at EIP " + std::to_string(Read<Word>(handler.record + offsetof(X86ExceptionRecord, address))));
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
    if(Read<Word>(handler.record + offsetof(X86ExceptionRecord, flags)) & 1)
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
    // Segment selectors remain owned by the translated task.
    const auto context = Read<X86ThreadContext>(task.handlers.back().record + ContextOffset + IntegerOffset);
    Set(UC_X86_REG_EDI, context.Edi);
    Set(UC_X86_REG_ESI, context.Esi);
    Set(UC_X86_REG_EBX, context.Ebx);
    Set(UC_X86_REG_EDX, context.Edx);
    Set(UC_X86_REG_ECX, context.Ecx);
    Set(UC_X86_REG_EAX, context.Eax);
    Set(UC_X86_REG_EBP, context.Ebp);
    Set(UC_X86_REG_EIP, context.Eip);
    Set(UC_X86_REG_EFLAGS, context.EFlags);
    Set(UC_X86_REG_ESP, context.Esp);
    task.handlers.pop_back();
}
} // namespace cxbx::portable
