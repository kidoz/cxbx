// SPDX-License-Identifier: MIT
#define POINTER_64 __ptr64
#include "win32/guest_entry.h"
#include "fs_emulation.h"
#include "guest_memory_range.h"
#include <cstring>

// The x86 kernel entry points use the live guest stack. Capture the caller
// before invoking any helper that would add another frame.
namespace
{
using GuestHandler = int(__cdecl*)(PEXCEPTION_RECORD, void*, PCONTEXT, void*);

struct Registration
{
    Registration* next;
    GuestHandler handler;
};

// These kernel calls all pop one 32-bit argument. Request the frame in
// each export explicitly so an optimized build still materializes it.
// The saved EBP and return address precede the argument on the stack.
void RaiseRecord(EXCEPTION_RECORD record, const void* frameAddress)
{
    const auto* frameWords = static_cast<const std::uint32_t*>(frameAddress);
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL;
    std::memcpy(&context.Ebp, frameWords, sizeof(context.Ebp));
    std::memcpy(&context.Eip, frameWords + 1, sizeof(context.Eip));
    context.Esp = reinterpret_cast<std::uint32_t>(frameAddress) + 12;
    record.ExceptionAddress = reinterpret_cast<void*>(context.Eip);
    auto* frame = static_cast<Registration*>(EmuExceptionChain());
    while(frame && frame != reinterpret_cast<Registration*>(UINTPTR_MAX))
    {
        if(frame->handler && frame->handler(&record, frame, &context, nullptr) != ExceptionContinueSearch)
        {
            return;
        }
        frame = frame->next;
    }
}

void RaiseExceptionFromGuest(const EXCEPTION_RECORD* source, const void* frameAddress)
{
    EmuSwapFS();
    EXCEPTION_RECORD record{};
    if(source)
    {
        record = *source;
    }
    else
    {
        record.ExceptionCode = 0xc000000d;
    }
    EmuSwapFS();
    RaiseRecord(record, frameAddress);
}
} // namespace

void cxbx::platform::RaiseGuestStatus(std::uint32_t status, const void* frameAddress)
{
    EXCEPTION_RECORD record{};
    record.ExceptionCode = status;
    RaiseRecord(record, frameAddress);
}

// These exports use the Xbox capture layout and x86 calling convention.
// Preserve their stack offsets independently of the Windows exception frame.
extern "C" __declspec(naked) VOID NTAPI EmuRtlCaptureContext(PVOID ContextRecord)
{
    __asm
        {
        pushfd
        pushad

        mov     esi, [esp+40]

        mov     dword ptr [esi], 10007h

        mov     eax, [esp]
        mov     [esi+208h], eax
        mov     eax, [esp+4]
        mov     [esi+20Ch], eax
        mov     eax, [esp+16]
        mov     [esi+210h], eax
        mov     eax, [esp+20]
        mov     [esi+214h], eax
        mov     eax, [esp+24]
        mov     [esi+218h], eax
        mov     eax, [esp+28]
        mov     [esi+21Ch], eax
        mov     eax, [esp+8]
        mov     [esi+220h], eax
        mov     eax, [esp+36]
        mov     [esi+224h], eax

        mov     ax, cs
        movzx   eax, ax
        mov     [esi+228h], eax
        mov     ax, ss
        movzx   eax, ax
        mov     [esi+234h], eax

        mov     eax, [esp+32]
        mov     [esi+22Ch], eax
        lea     eax, [esp+44]
        mov     [esi+230h], eax

        popad
        popfd
        ret     4
        }
}

extern "C" __declspec(naked) USHORT NTAPI EmuRtlCaptureStackBackTrace(ULONG FramesToSkip, ULONG FramesToCapture, PVOID* BackTrace, PULONG BackTraceHash)
{
    __asm
        {
        push    ebx
        push    esi
        push    edi
        push    0

        mov     ebx, [esp+20h]
        test    ebx, ebx
        jz      capture_hash_init_done
        mov     dword ptr [ebx], 0

    capture_hash_init_done:
        xor     eax, eax
        xor     ecx, ecx
        mov     esi, [esp+14h]
        mov     edi, [esp+1Ch]
        mov     ebx, [esp+10h]
        mov     edx, ebp

    capture_next:
        cmp     ecx, 8
        jae     capture_done
        cmp     ecx, esi
        jb      capture_advance_frame
        cmp     eax, [esp+18h]
        jae     capture_done
        test    edi, edi
        jz      capture_hash_frame
        mov     [edi+eax*4], ebx

    capture_hash_frame:
        add     [esp], ebx
        inc     eax

    capture_advance_frame:
        inc     ecx
        test    edx, edx
        jz      capture_done
        mov     ebx, [edx+4]
        test    ebx, ebx
        jz      capture_done
        mov     edx, [edx]
        jmp     capture_next

    capture_done:
        mov     ebx, [esp+20h]
        test    ebx, ebx
        jz      capture_return
        mov     ecx, [esp]
        mov     [ebx], ecx

    capture_return:
        add     esp, 4
        pop     edi
        pop     esi
        pop     ebx
        ret     10h
        }
}

extern "C" __declspec(naked) ULONG NTAPI EmuRtlWalkFrameChain(PVOID* Callers, ULONG Count, ULONG Flags)
{
    __asm
        {
        push    ebx
        push    esi
        push    edi

        xor     eax, eax
        mov     edi, [esp+10h]
        mov     esi, [esp+14h]
        cmp     esi, 8
        jbe     walk_count_ready
        mov     esi, 8

    walk_count_ready:
        test    edi, edi
        jz      walk_done
        test    esi, esi
        jz      walk_done

        mov     ebx, [esp+0Ch]
        mov     [edi], ebx
        inc     eax

        mov     edx, ebp

    walk_next:
        cmp     eax, esi
        jae     walk_done
        test    edx, edx
        jz      walk_done
        mov     ebx, [edx+4]
        test    ebx, ebx
        jz      walk_done
        mov     [edi+eax*4], ebx
        inc     eax
        mov     edx, [edx]
        jmp     walk_next

    walk_done:
        pop     edi
        pop     esi
        pop     ebx
        ret     0Ch
        }
}

extern "C" VOID NTAPI EmuRtlUnwind(PVOID TargetFrame, PVOID TargetIp, PEXCEPTION_RECORD ExceptionRecord, PVOID ReturnValue)
{
    // The guest CRT uses a targeted unwind for thread exit. Run each
    // intervening finally block so it can signal its join semaphore.
    const auto target = reinterpret_cast<std::uintptr_t>(TargetFrame);
    auto* entry = static_cast<Registration*>(EmuExceptionChain());
    const auto first = reinterpret_cast<std::uintptr_t>(entry);
    const auto stack = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    if(!entry || first <= stack || first >= target || target > UINTPTR_MAX - sizeof(Registration) ||
       (first | target) % alignof(Registration) != 0)
        return;

    EmuSwapFS();
    const bool readable = EmuIsReadableMemoryRange(entry, target - first + sizeof(Registration)) &&
                          (!ExceptionRecord || EmuIsReadableMemoryRange(ExceptionRecord, sizeof(*ExceptionRecord)));
    EmuSwapFS();
    if(!readable)
        return;

    // Check that the target belongs to this stack before dispatching.
    for(auto* frame = entry; frame != TargetFrame; frame = frame->next)
    {
        const auto address = reinterpret_cast<std::uintptr_t>(frame);
        const auto next = reinterpret_cast<std::uintptr_t>(frame->next);
        if(next < address + sizeof(Registration) || next > target || next % alignof(Registration))
            return;
    }
    CONTEXT context{};
    context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    context.Eip = reinterpret_cast<DWORD>(TargetIp);
    context.Eax = reinterpret_cast<DWORD>(ReturnValue);
    std::memcpy(&context.Ebp, __builtin_frame_address(0), sizeof(context.Ebp));
    context.Esp = static_cast<DWORD>(stack + 24); // saved EBP, return address and four arguments
    EXCEPTION_RECORD record{};
    if(ExceptionRecord)
        record = *ExceptionRecord;
    else
    {
        record.ExceptionCode = 0xc0000027; // STATUS_UNWIND
        record.ExceptionAddress = TargetIp;
    }
    record.ExceptionFlags |= 2; // EXCEPTION_UNWINDING
    while(entry != TargetFrame)
    {
        auto* next = entry->next;
        if(entry->handler && entry->handler(&record, entry, &context, nullptr) != ExceptionContinueSearch)
            return;
        __asm
            {
            mov eax, next
            mov fs:[0], eax
            }
        entry = next;
    }
}

extern "C" VOID NTAPI EmuRtlRaiseException(PEXCEPTION_RECORD record)
{
    RaiseExceptionFromGuest(record, __builtin_frame_address(0));
}

extern "C" VOID NTAPI EmuRtlRaiseStatus(NTSTATUS status)
{
    cxbx::platform::RaiseGuestStatus(status, __builtin_frame_address(0));
}

extern "C" VOID NTAPI EmuExRaiseException(PEXCEPTION_RECORD record)
{
    RaiseExceptionFromGuest(record, __builtin_frame_address(0));
}

extern "C" VOID NTAPI EmuExRaiseStatus(NTSTATUS status)
{
    cxbx::platform::RaiseGuestStatus(status, __builtin_frame_address(0));
}
