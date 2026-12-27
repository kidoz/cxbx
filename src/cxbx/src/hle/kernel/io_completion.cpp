#define _XBOXKRNL_LOCAL_
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
}
#ifdef _DEBUG_TRACE
#include "core/trace.h"
#include <cstdio>
#endif
#include <map>
#include <mutex>

#include "guest_completion.h"
#include "win32/native_status.h"

#include "emulation_runtime.h"
#include "win32/native_thread.h"
#include "fs_emulation.h"
#include "io_completion.h"
#include "thread_suspend.h"

// On the Xbox an IO completion routine runs as a KERNEL apc at APC_LEVEL,
// which blocks delivery of further apcs until it returns. The host models it
// as a USER apc, and those nest: if the completion routine below enters an
// alertable wait, the next queued apc is delivered inside it, recursively --
// NFS Underground chained ~28k deliveries this way and died of stack
// exhaustion. Track the per-thread apc depth; the dispatcher-wait polls go
// non-alertable while it is nonzero, which serializes delivery exactly like
// APC_LEVEL does.
static thread_local ULONG ioCompletionDepth = 0;

bool EmuCanDeliverIoApc()
{
    return ioCompletionDepth == 0;
}

namespace
{
struct IoCompletionScope
{
    IoCompletionScope() { ++ioCompletionDepth; }
    ~IoCompletionScope() { --ioCompletionDepth; }
};

enum class ApcKind
{
    User,
    IoCompletion
};
} // namespace

// QueueUserAPC delivers a single word in host FS. Keep the three Xbox
// arguments until dispatch, or discard them if the target exits first.
using GuestApcRoutine = void(NTAPI*)(PVOID, PVOID, PVOID);
struct GuestApc
{
    DWORD threadId;
    ApcKind kind;
    GuestApcRoutine routine;
    PVOID first;
    PVOID second;
    PVOID third;
};

static std::mutex g_GuestApcMutex;
static auto& EmuPendingApcs()
{
    static std::map<::ULONG_PTR, GuestApc> pending;
    return pending;
}

void EmuDiscardThreadApcs()
{
    const DWORD id = GetCurrentThreadId();
    const std::lock_guard lock(g_GuestApcMutex);
    std::erase_if(EmuPendingApcs(), [id](const auto& entry)
                  { return entry.second.threadId == id; });
}

static void CALLBACK EmuDispatchGuestApc(::ULONG_PTR key)
{
    GuestApc apc{};
    {
        const std::lock_guard lock(g_GuestApcMutex);
        const auto found = EmuPendingApcs().find(key);
        if(found == EmuPendingApcs().end())
        {
            return;
        }
        apc = found->second;
        EmuPendingApcs().erase(found);
    }
    EmuEnterGuestApc();
    // The exported dispatcher is a host thunk. It switches FS only around
    // the title's completion routine and tracks nested alertable waits.
    if(apc.routine == reinterpret_cast<GuestApcRoutine>(&xboxkrnl::NtUserIoApcDispatcher))
    {
        xboxkrnl::NtUserIoApcDispatcher(apc.first, static_cast<xboxkrnl::PIO_STATUS_BLOCK>(apc.second),
                                        reinterpret_cast<ULONG>(apc.third));
        return;
    }
    const auto invoke = [&apc]
    {
        EmuSwapFS(); // Xbox FS
        apc.routine(apc.first, apc.second, apc.third);
        EmuSwapFS(); // Win2k/XP FS
    };
    if(apc.kind == ApcKind::IoCompletion)
    {
        const IoCompletionScope completion;
        invoke();
        return;
    }
    invoke();
}

static bool QueueApc(ApcKind kind, HANDLE ThreadHandle, PVOID ApcRoutine,
                     PVOID ApcArgument1, PVOID ApcArgument2, PVOID ApcArgument3)
{
    if(ThreadHandle == nullptr || ApcRoutine == nullptr)
    {
        return false;
    }

    const std::lock_guard lock(g_GuestApcMutex);
    static ::ULONG_PTR nextKey = 0;
    while(EmuPendingApcs().contains(nextKey))
    {
        ++nextKey;
    }
    const auto key = nextKey++;
    EmuPendingApcs().emplace(key, GuestApc{ cxbx::platform::NativeThread{ ThreadHandle }.Id(), kind,
                                            reinterpret_cast<GuestApcRoutine>(ApcRoutine), ApcArgument1, ApcArgument2, ApcArgument3 });
    const bool queued = cxbx::platform::NativeThread{ ThreadHandle }.QueueApc(EmuDispatchGuestApc, key);
    if(!queued)
    {
        EmuPendingApcs().erase(key);
    }
    return queued;
}

bool EmuQueueGuestApc(HANDLE thread, PVOID routine, PVOID first, PVOID second, PVOID third)
{
    return QueueApc(ApcKind::User, thread, routine, first, second, third);
}

void EmuQueueIoCompletion(PVOID routine, PVOID context, PVOID statusBlock)
{
    if(!QueueApc(ApcKind::IoCompletion, GetCurrentThread(), routine, context, statusBlock, nullptr))
    {
        EmuWarning("Could not queue file completion APC");
    }
}

// * 0x00E8 - NtUserIoApcDispatcher
// ******************************************************************
XBSYSAPI EXPORTNUM(232) VOID NTAPI xboxkrnl::NtUserIoApcDispatcher(
    PVOID ApcContext,
    PIO_STATUS_BLOCK IoStatusBlock,
    ULONG Reserved)
{
// Note: This function is called within Win2k/XP context, so no EmuSwapFS here

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuKrnl (0x%X): NtUserIoApcDispatcher\n"
               "(\n"
               "   ApcContext           : 0x%p\n"
               "   IoStatusBlock        : 0x%p\n"
               "   Reserved             : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), ApcContext, IoStatusBlock, Reserved);
    }
#endif

    // XAPI overlapped IO passes this kernel export as the NtReadFile /
    // NtWriteFile ApcRoutine with the title's completion routine as
    // ApcContext. The real dispatcher (xboxkrnl 5455 NtUserIoApcDispatcher)
    // computes FileIOCompletionRoutine-style arguments from the IOSB:
    //   success: ApcContext(0, Information, IoStatusBlock)
    //   error  : ApcContext(RtlNtStatusToDosError(Status), 0, IoStatusBlock)
    // The old shim here always passed the 0xC0000000 severity MASK as
    // dwErrorCode (and Status as the byte count), so titles saw every
    // completed read as failed — Turok Evolution mapped that to its
    // dirty-disc screen.
    // A title can submit overlapped file I/O with the dispatcher but
    // without a completion callback. The host already updated the IOSB.
    if(ApcContext == nullptr)
    {
        return;
    }

    const auto result = cxbx::kernel::CompleteIo(IoStatusBlock->u1.Status, (ULONG)IoStatusBlock->Information, cxbx::platform::NativeDosError);
    const ULONG dwErrorCode = result.error;
    const ULONG dwBytes = result.bytes;

    const IoCompletionScope completion;

    EmuSwapFS(); // Xbox FS

    __asm
        {
        pushad

        mov eax, IoStatusBlock
        mov ecx, dwBytes
        mov edx, dwErrorCode

        push eax
        push ecx
        push edx
        call ApcContext

        popad
        }

    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    printf("EmuKrnl (0x%X): NtUserIoApcDispatcher Completed\n", cxbx::trace::HostThreadId());
#endif

    return;
}
