// SPDX-License-Identifier: MIT
#define POINTER_64 __ptr64
#include "win32/exception_dispatch.h"
#include "win32/x86_context.h"
#include "fs_emulation.h"
#include "guest_memory_range.h"
#include "seh_chain_policy.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace cxbx::platform
{
namespace
{
ExceptionHandlers handlers{};
PVOID registration{};

X86Fault Decode(const EXCEPTION_POINTERS& pointers)
{
    const auto& original = *pointers.ExceptionRecord;
    auto& native = *pointers.ContextRecord;
    X86ExceptionRecord record{};
    record.code = original.ExceptionCode;
    record.flags = original.ExceptionFlags;
    record.nested = reinterpret_cast<std::uint32_t>(original.ExceptionRecord);
    record.address = reinterpret_cast<std::uint32_t>(original.ExceptionAddress);
    record.count = original.NumberParameters;
    std::copy_n(original.ExceptionInformation, (std::min<std::size_t>)(record.count, record.information.size()),
                record.information.begin());
    return { record, ReadRegisters(native), native.ContextFlags, BorrowFloatingPoint(native) };
}

bool ReadableInOneRegion(std::uintptr_t address, std::size_t bytes)
{
    return address && bytes <= EmuReadableRegionSize(reinterpret_cast<const void*>(address));
}

// seh_chain_policy.h's link reader for the handler's chain repair: a record
// counts as readable only when its link is, so the walk never faults on a
// crashed context's chain.
static bool EmuSehReadNextLink(void* /*Context*/, std::uint32_t Record,
                               std::uint32_t* Next)
{
    if(!ReadableInOneRegion(Record, sizeof(std::uint32_t)))
    {
        return false;
    }
    *Next = *(const std::uint32_t*)Record;
    return true;
}

// A stack probe reaches the guard page immediately below StackLimit before
// Windows updates the TIB. Our first-chance handler must resume that access
// without entering the general guest-fault path: logging and FS-role swaps use
// enough stack to turn ordinary growth into a fatal nested exception.
static bool EmuTryContinueStackGuard(LPEXCEPTION_POINTERS e)
{
    static const DWORD StackGuardViolation = 0x80000001UL;

    if(e == NULL || e->ExceptionRecord == NULL || e->ContextRecord == NULL ||
       e->ExceptionRecord->ExceptionCode != StackGuardViolation ||
       e->ExceptionRecord->NumberParameters < 2)
    {
        return false;
    }

    NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
    const ULONG OldLimit = (ULONG)Tib->StackLimit;
    const ULONG FaultAddress =
        (ULONG)e->ExceptionRecord->ExceptionInformation[1];
    const ULONG Esp = (ULONG)e->ContextRecord->Esp;
    SYSTEM_INFO SystemInfo;
    GetSystemInfo(&SystemInfo);
    const ULONG PageSize = SystemInfo.dwPageSize;

    if(PageSize == 0 || OldLimit < PageSize || Esp < OldLimit ||
       FaultAddress < OldLimit - PageSize || FaultAddress >= OldLimit)
    {
        return false;
    }

    MEMORY_BASIC_INFORMATION mbi;
    if(VirtualQuery((LPCVOID)FaultAddress, &mbi, sizeof(mbi)) != sizeof(mbi) ||
       mbi.State != MEM_COMMIT || (ULONG)mbi.BaseAddress != OldLimit - PageSize)
    {
        return false;
    }

    Tib->StackLimit = mbi.BaseAddress;
    return true;
}

void RepairHostStack(const X86ThreadContext& context)
{
    // SEH self-heal (host-side exceptions, content-swap mode only):
    // RtlDispatchException walks the FS:[0] chain AFTER this handler returns
    // and rejects it wholesale if a registration record lies outside the
    // TIB's [StackLimit, StackBase], turning any recoverable host C++ throw
    // -- e.g. d3d8's internal D3DERR_INVALIDCALL -- into process death. The
    // chain itself is intact, so recompute the real stack extent from ESP and
    // repair the bounds before dispatch continues.
    //
    // MUST stay gated on the content-swap: in legacy (non-swap) mode
    // NtTib.StackBase permanently holds the guest TLS pointer (fs:[0x04], see
    // EmuGenerateFS), and overwriting it here destroys the thread's XAPI TLS
    // -- the guest's SetLastError then dereferences stack garbage and dies
    // (seen on Turok Evolution and NestopiaX 1.3). Under the swap the slots
    // are re-applied from per-role storage at every boundary, so a backstop
    // repair of the live TIB is safe.
    if(g_bEmuFSContentSwap && context.Eip >= 0x10000000)
    {
        NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
        ULONG Esp = context.Esp;

        if(Esp < (ULONG)Tib->StackLimit || Esp >= (ULONG)Tib->StackBase)
        {
            MEMORY_BASIC_INFORMATION mbi;
            if(VirtualQuery((LPCVOID)Esp, &mbi, sizeof(mbi)) == sizeof(mbi) &&
               mbi.State == MEM_COMMIT)
            {
                // Top of the stack reservation = end of the last region that
                // shares ESP's AllocationBase.
                ULONG AllocBase = (ULONG)mbi.AllocationBase;
                ULONG Top = (ULONG)mbi.BaseAddress + mbi.RegionSize;
                MEMORY_BASIC_INFORMATION next;
                for(ULONG i = 0; i < 64; i++)
                {
                    if(VirtualQuery((LPCVOID)Top, &next, sizeof(next)) != sizeof(next) ||
                       (ULONG)next.AllocationBase != AllocBase || next.State == MEM_FREE)
                    {
                        break;
                    }
                    Top = (ULONG)next.BaseAddress + next.RegionSize;
                }

                static volatile LONG RepairCount = 0;
                if(InterlockedIncrement(&RepairCount) <= 5)
                {
                    printf("Emu (0x%lX): TIB stack bounds repaired for host dispatch: "
                           "StackBase 0x%p->0x%.08lX StackLimit 0x%p->0x%.08lX (ESP 0x%.08lX)\n",
                           GetCurrentThreadId(), Tib->StackBase, Top,
                           Tib->StackLimit, AllocBase, Esp);
                    fflush(stdout);
                }

                // StackLimit must be permissive: the committed-region base is
                // too tight -- RtlUnwind runs deeper than the throw point via
                // normal guard-page growth, and validating against a tight
                // limit raises STATUS_BAD_STACK mid-unwind. The bottom of the
                // reservation can never falsely reject a live frame.
                Tib->StackLimit = (PVOID)AllocBase;
                Tib->StackBase = (PVOID)Top;
            }
        }

        // Prune stale SEH records: the content-swap can restore a chain
        // head captured when the stack was deeper. Those functions have long
        // returned, and unwinding through their dead records raises
        // STATUS_BAD_STACK (0xC0000028) mid-unwind. The stack grows down, so
        // every live registration of the faulting context sits above its
        // ESP -- in the chain this handler inherited, records below it are
        // the dead ones (seh_chain_policy.h).
        //
        // Rewire this handler's own frame past them; never overwrite
        // TIB->ExceptionList. The frame is the chain head right now (the
        // prologue registered it after the fault, below the faulting ESP
        // like every frame since) and the epilogue restores FS:[0] from its
        // link, so a repair written to the TIB alone is undone on return --
        // and skipping the head unlinks the frame itself, leaving every
        // __try further down this handler unguarded. A wild EIP then killed
        // the process on the instruction-byte read (Arx Fatalis, ~30 s in).
        {
            char FrameFloor = 0;
            struct SehRecord
            {
                SehRecord* Next;
                void* Handler;
            };
            SehRecord* Own = (SehRecord*)Tib->ExceptionList;

            if((ULONG)Own > (ULONG)&FrameFloor && (ULONG)Own < Esp &&
               Esp >= (ULONG)Tib->StackLimit && Esp < (ULONG)Tib->StackBase &&
               ReadableInOneRegion(reinterpret_cast<std::uintptr_t>(Own), sizeof(SehRecord)))
            {
                const EmuSehPrune Prune =
                    EmuSehPruneStaleRecords((ULONG)Own->Next, Esp,
                                            EmuSehReadNextLink, nullptr);
                if(Prune.Rewire)
                {
                    static volatile LONG PruneCount = 0;
                    if(InterlockedIncrement(&PruneCount) <= 5)
                    {
                        printf("Emu (0x%lX): SEH chain repaired for host dispatch: "
                               "0x%.08lX -> 0x%.08X (%u stale records below ESP 0x%.08lX pruned)\n",
                               GetCurrentThreadId(), (ULONG)Own->Next, Prune.Link,
                               Prune.Pruned, Esp);
                        fflush(stdout);
                    }
                    Own->Next = (SehRecord*)Prune.Link;
                }
            }
        }
    }
}

// This runs on the faulting thread. Changes to the saved registers take
// effect only when returning to the interrupted instruction stream.
LONG Dispatch(EXCEPTION_POINTERS& pointers, FaultStage stage)
{
    auto fault = Decode(pointers);
    if(stage == FaultStage::FirstChance)
    {
        handlers.trace(fault);
    }

    EmuFsSwapEnsureRole(fault.registers.Eip < 0x10000000);
    if(stage == FaultStage::FirstChance)
    {
        RepairHostStack(fault.registers);
        if(handlers.intercept(fault))
        {
            WriteRegisters(*pointers.ContextRecord, fault.registers, fault.floating);
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }

    const bool guest = EmuIsXboxFS();
    if(guest)
    {
        EmuSwapFS();
    }
    const auto result = handlers.dispatch(fault, stage);
    if(result == FaultAction::Resume || result == FaultAction::ExitWorker)
    {
        WriteRegisters(*pointers.ContextRecord, fault.registers, fault.floating);
    }
    // A redirected worker exits through host code, with the host FS active.
    if(guest && result != FaultAction::ExitWorker)
    {
        EmuSwapFS();
    }
    switch(result)
    {
        case FaultAction::Resume:
        case FaultAction::ExitWorker:
            return EXCEPTION_CONTINUE_EXECUTION;
        case FaultAction::Handle:
            return EXCEPTION_EXECUTE_HANDLER;
        case FaultAction::Search:
            return EXCEPTION_CONTINUE_SEARCH;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI FirstChance(LPEXCEPTION_POINTERS e)
{
    // A native driver can raise the Visual C++ thread-name notification
    // during startup. Leave it to the caller's SEH handler without walking
    // the stack or taking stdio locks on a driver thread.
    const auto& record = *e->ExceptionRecord;
    if(record.ExceptionCode == 0x406D1388u && record.NumberParameters == 4 &&
       record.ExceptionInformation[0] == 0x1000 && record.ExceptionInformation[3] == 0)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    if(EmuTryContinueStackGuard(e))
    {
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    // The fence-dump watchdog probes arbitrary suspended-thread stack words with
    // SEH-guarded reads (EmuLooksLikeReturnAddress) that may land on unmapped or
    // guest-physical-range addresses. Those faults are expected and handled by
    // the probe's own __except; routing them through the physical/MMIO emulator
    // or the dump path below defeats that guard and produces an endless fault
    // storm that burns a core and masquerades as a title hang. Defer any fault
    // on the watchdog thread to frame SEH.
    if(handlers.watchdog())
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    return Dispatch(*e, FaultStage::FirstChance);
}

static LONG WINAPI EmuUnhandledExceptionFilter(LPEXCEPTION_POINTERS e)
{
    if(e != NULL && e->ExceptionRecord != NULL && e->ContextRecord != NULL)
    {
        printf("UNHANDLED| code=0x%08lX eip=0x%08lX addr=0x%08lX esp=0x%08lX\n",
               e->ExceptionRecord->ExceptionCode, (ULONG)e->ContextRecord->Eip,
               e->ExceptionRecord->NumberParameters >= 2 ? (ULONG)e->ExceptionRecord->ExceptionInformation[1] : 0,
               (ULONG)e->ContextRecord->Esp);
        fflush(stdout);
    }

    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

// Resolve a host-side address to "module.dll+0xOFFSET" for the vectored dump.
// Guest addresses (below Cxbx.dll's 0x10000000 base) and values that are not
// inside a mapped PE image resolve to NULL so callers can skip them.
// VirtualQuery's AllocationBase doubles as the module handle for any address
// inside a loaded image.
const char* DescribeHostAddress(std::uint32_t Address, char* Buffer, size_t BufferSize)
{
    MEMORY_BASIC_INFORMATION mbi;

    if(Address < 0x10000000)
    {
        return NULL;
    }
    if(VirtualQuery((LPCVOID)Address, &mbi, sizeof(mbi)) != sizeof(mbi))
    {
        return NULL;
    }
    if(mbi.State != MEM_COMMIT || mbi.AllocationBase == NULL)
    {
        return NULL;
    }

    char Path[MAX_PATH];
    if(GetModuleFileNameA((HMODULE)mbi.AllocationBase, Path, sizeof(Path)) == 0)
    {
        return NULL; // committed but not a PE image (heap, stack, file mapping)
    }

    const char* Name = strrchr(Path, '\\');
    Name = (Name != NULL) ? Name + 1 : Path;
    _snprintf(Buffer, BufferSize - 1, "%s+0x%lX", Name, Address - (ULONG)mbi.AllocationBase);
    Buffer[BufferSize - 1] = '\0';
    return Buffer;
}

void DumpHostStack(const X86ThreadContext& registers)
{
    // TIB sanity: RtlDispatchException rejects the whole SEH chain (and the
    // exception goes unhandled) when a registration record lies outside
    // [StackLimit, StackBase]. Under the FS content-swap on guest-created
    // threads those bounds may not describe the stack actually in use, so
    // print the verdict and walk the chain with module attribution.
    {
        NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
        ULONG Esp = registers.Esp;
        bool EspInBounds = (Esp >= (ULONG)Tib->StackLimit && Esp < (ULONG)Tib->StackBase);

        printf("Emu (0x%lX): Vectored TIB: StackBase=0x%p StackLimit=0x%p ExceptionList=0x%p (ESP %s bounds)\n",
               GetCurrentThreadId(), Tib->StackBase, Tib->StackLimit, Tib->ExceptionList,
               EspInBounds ? "inside" : "OUTSIDE");

        // Follow saved EBP links only inside the current committed stack.
        // Optimized guest code can reuse EBP. Keep the scan below separate.
        const auto stackBase = reinterpret_cast<ULONG>(Tib->StackBase);
        ULONG frame = registers.Ebp;
        for(ULONG depth = 0; EspInBounds && depth < 24; ++depth)
        {
            ULONG pair[2]{};
            if((frame & 3U) != 0 || frame < Esp || frame >= stackBase ||
               stackBase - frame < sizeof(pair) || !ReadableInOneRegion(frame, sizeof(pair)) ||
               !EmuReadMemory(reinterpret_cast<const void*>(frame), pair, sizeof(pair)) ||
               pair[1] == 0)
            {
                break;
            }
            printf("Emu (0x%lX): Vectored chain[%lu] ebp=0x%08lX next=0x%08lX ret=0x%08lX\n",
                   GetCurrentThreadId(), depth, frame, pair[0], pair[1]);
            if(pair[0] <= frame)
            {
                break;
            }
            frame = pair[0];
        }

        struct SehRecord
        {
            SehRecord* Next;
            void* Handler;
        };
        SehRecord* Rec = (SehRecord*)Tib->ExceptionList;
        char Where[MAX_PATH + 16];
        for(ULONG i = 0; i < 8 && Rec != (SehRecord*)0xFFFFFFFF; i++)
        {
            if(!ReadableInOneRegion((ULONG)Rec, sizeof(SehRecord)))
            {
                printf("Emu (0x%lX): Vectored SEH[%lu] 0x%p UNREADABLE -- chain broken.\n",
                       GetCurrentThreadId(), i, Rec);
                break;
            }

            bool RecInBounds = ((ULONG)Rec >= (ULONG)Tib->StackLimit &&
                                (ULONG)Rec < (ULONG)Tib->StackBase);
            const char* HandlerName =
                DescribeHostAddress((ULONG)Rec->Handler, Where, sizeof(Where));
            printf("Emu (0x%lX): Vectored SEH[%lu] rec=0x%p%s handler=0x%p%s%s\n",
                   GetCurrentThreadId(), i, Rec, RecInBounds ? "" : " (OUTSIDE stack bounds)",
                   Rec->Handler, HandlerName != NULL ? " = " : "",
                   HandlerName != NULL ? HandlerName : "");
            Rec = Rec->Next;
        }
    }
}

void InstallUnhandledFilter()
{
    SetUnhandledExceptionFilter(EmuUnhandledExceptionFilter);
}

void InstallExceptionHandlers(const ExceptionHandlers& callbacks)
{
    if(!registration)
    {
        handlers = callbacks;
        registration = AddVectoredExceptionHandler(1, FirstChance);
    }
}

void RemoveExceptionHandlers()
{
    if(registration)
    {
        RemoveVectoredExceptionHandler(registration);
        registration = nullptr;
    }
}

int FilterGuestException(LPEXCEPTION_POINTERS pointers)
{
    return Dispatch(*pointers, FaultStage::EntryFilter);
}
} // namespace cxbx::platform
