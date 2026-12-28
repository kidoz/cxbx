// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->fs_emulation.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#define _XBOXKRNL_LOCAL_

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace xboxkrnl
{
#include <xboxkrnl/xboxkrnl.h>
};

#include "emulation_runtime.h"
#include "fs_content_swap_policy.h"
#include "fs_emulation.h"
#include "ldt_emulation.h"

#undef FIELD_OFFSET // prevent macro redefinition warnings
#include <windows.h>
#include "emu_stack_precommit.h"
#include <cstdio>
#include <cstdlib>
#include "core/guest_thread_environment.h"
#include <intrin.h>
#include <map>
#include <memory>
#include <new>
#include <mutex>

// ******************************************************************
// * data: EmuAutoSleepRate
// ******************************************************************
uint32 EmuAutoSleepRate = -1;
bool g_bEmuFSUnavailable = false;
bool g_bEmuFSContentSwap = true;
bool g_EmuSeparateIrql = false;
namespace
{
// XAPI follows fs:[0x28] to KTHREAD.Process to set the scheduling
// quantum. Every guest thread sees the same process, including fibers.
struct GuestProcess
{
    std::uint32_t reserved[5];
    std::uint32_t threadQuantum;
};
static_assert(offsetof(GuestProcess, threadQuantum) == 0x14);
constexpr std::size_t ThreadProcessOffset = 0x44;
static_assert(ThreadProcessOffset + sizeof(GuestProcess*) <= sizeof(xboxkrnl::KTHREAD));
GuestProcess guestProcess{};

struct NativeEnvironment
{
    xboxkrnl::ETHREAD thread{};
    xboxkrnl::KPCR pcr{};
    std::unique_ptr<uint08[]> tls;
    uint16 selector{};
    unsigned long userPointer{};
    bool installed{};
    bool legacyGuest{};
};

// Destruction is explicit because guest threads may exit through ExitThread.
// The registered ETHREAD must stay alive until the host FS is restored.
thread_local NativeEnvironment* environment{};
thread_local cxbx::kernel::FsRoles roles{};
thread_local EmuGuestTiming timing{};
thread_local cxbx::ProfileTime guestStart{};
thread_local bool swapActive{};

cxbx::kernel::FsSlots ReadSlots()
{
    return { __readfsdword(0x1c), __readfsdword(0x20), __readfsdword(0x24),
             __readfsdword(0x28), __readfsdword(0x04), __readfsdword(cxbx::kernel::DpcActiveOffset) };
}

void WriteFsDword(std::uint32_t offsetValue, std::uint32_t wordValue)
{
    // Clang's x86 MS ABI provides intrinsic FS reads only.
    __asm
    {
        mov ecx, offsetValue
        mov eax, wordValue
        mov fs:[ecx], eax
    }
}

void WriteSlots(const cxbx::kernel::FsSlots& slots)
{
    WriteFsDword(0x1c, slots.selfPcr);
    WriteFsDword(0x20, slots.prcb);
    WriteFsDword(0x24, slots.irqlOrThreadId);
    WriteFsDword(0x28, slots.currentThread);
    WriteFsDword(0x04, slots.stackBase);
    WriteFsDword(cxbx::kernel::DpcActiveOffset, slots.dpcActive);
}

void ExchangeRoles()
{
    const auto live = ReadSlots();
    const bool leavingGuest = roles.IsGuest(live.selfPcr);
    if(!leavingGuest && timing.enabled)
    {
        guestStart = cxbx::ProfileNow();
    }
    const auto next = roles.Exchange(live, g_EmuSeparateIrql);
    WriteSlots(next);
    if(leavingGuest && timing.enabled && guestStart)
    {
        timing.elapsed += cxbx::ProfileNow() - guestStart;
        ++timing.returns;
        guestStart = 0;
    }
}
} // namespace

EmuGuestTiming EmuTakeGuestTiming()
{
    const auto previous = timing;
    timing = { swapActive, 0, 0 };
    return previous;
}

void* EmuExceptionChain()
{
    return reinterpret_cast<void*>(__readfsdword(0));
}

// Called with host FS active. Selector mode has a separate KPCR, while
// both overlay modes save the guest slot when entering the kernel.
bool EmuGuestDpcActive()
{
    if(!environment || !environment->installed)
    {
        return false;
    }
    if(environment->selector)
    {
        static_assert(cxbx::kernel::DpcActiveOffset < sizeof(environment->pcr));
        return reinterpret_cast<const unsigned char*>(&environment->pcr)[cxbx::kernel::DpcActiveOffset] != 0;
    }
    return (roles.guest.dpcActive & 0xffu) != 0;
}

void EmuResetGuestIrql()
{
    if(!g_EmuSeparateIrql)
    {
        __asm mov byte ptr fs : [0x24], 0
    }
}

bool EmuIsXboxFS()
{
    if(g_bEmuFSUnavailable)
    {
        return swapActive ? roles.IsGuest(__readfsdword(0x1c)) : environment && environment->legacyGuest;
    }
    return __readfsbyte(0x16) == 1;
}

// Exception unwinding can bypass a matching switch. Recheck the live role.
void EmuFsSwapEnsureRole(bool xbox)
{
    if(swapActive && roles.IsGuest(__readfsdword(0x1c)) != xbox)
    {
        ExchangeRoles();
    }
}

void EmuSwapFS()
{
    if(g_bEmuFSUnavailable)
    {
        if(swapActive)
        {
            ExchangeRoles();
        }
        else if(environment && environment->installed)
        {
            // The legacy overlay keeps the guest pointers installed. Preserve
            // the host thread ID and isolate the guest DPC flag on each swap.
            auto& current = environment->legacyGuest ? roles.guest : roles.host;
            current.dpcActive = __readfsdword(cxbx::kernel::DpcActiveOffset);
            environment->legacyGuest = !environment->legacyGuest;
            WriteFsDword(cxbx::kernel::DpcActiveOffset,
                         environment->legacyGuest ? roles.guest.dpcActive : roles.host.dpcActive);
            WriteFsDword(0x24, environment->legacyGuest ? roles.guest.irqlOrThreadId : roles.host.irqlOrThreadId);
        }
        return;
    }
    static uint32 interceptions = 0;
    __asm
    {
        mov ax, fs:[0x14]
        mov fs, ax
    }
    if(interceptions++ >= EmuAutoSleepRate)
    {
        if(EmuIsXboxFS())
        {
            --interceptions;
            return;
        }
        Sleep(1);
        interceptions = 0;
    }
}

// Cross-thread ETHREAD lookup. The suspend path must read a TARGET thread's
// KernelApcDisable (Tcb+0x68) to know whether it sits inside a critical
// region, but the ETHREAD itself is thread-local. Registered on creation,
// removed before the owning thread deletes it; reads copy the value while the
// lock is held, so a concurrent teardown cannot free the object mid-read.
static std::mutex g_EmuThreadRegistryMutex;
static std::map<DWORD, xboxkrnl::ETHREAD*> g_EmuThreadRegistry;

static void EmuRegisterCurrentThread()
{
    const std::lock_guard<std::mutex> Lock(g_EmuThreadRegistryMutex);
    g_EmuThreadRegistry[GetCurrentThreadId()] = &environment->thread;
}

static void EmuDeregisterCurrentThread()
{
    const std::lock_guard<std::mutex> Lock(g_EmuThreadRegistryMutex);
    g_EmuThreadRegistry.erase(GetCurrentThreadId());
}

long EmuGetThreadKernelApcDisable(DWORD ThreadId)
{
    const std::lock_guard<std::mutex> Lock(g_EmuThreadRegistryMutex);
    auto Entry = g_EmuThreadRegistry.find(ThreadId);
    if(Entry == g_EmuThreadRegistry.end() || Entry->second == NULL)
        return 0;
    return *(long*)((uint08*)&Entry->second->Tcb + 0x68);
}

static NativeEnvironment& CurrentEnvironment()
{
    if(!environment)
    {
        environment = new NativeEnvironment{};
        environment->thread.UniqueThread = GetCurrentThreadId();
        EmuRegisterCurrentThread();
    }
    return *environment;
}

void* EmuGetCurrentThread()
{
    return &CurrentEnvironment().thread.Tcb;
}

void EmuAdjustCurrentThreadKernelApcDisable(long Delta)
{
    long* KernelApcDisable = (long*)((uint08*)EmuGetCurrentThread() + 0x68);
    *KernelApcDisable += Delta;
}

// ******************************************************************
// * func: EmuInitFS
// ******************************************************************
void EmuInitFS()
{
    char fsSwapValue[2] = {};
    const DWORD fsSwapValueLength =
        GetEnvironmentVariableA("CXBX_FS_SWAP", fsSwapValue, sizeof(fsSwapValue));
    const char* fsSwapOverride =
        fsSwapValueLength != 0 && fsSwapValueLength < sizeof(fsSwapValue)
            ? fsSwapValue
            : nullptr;
    g_bEmuFSContentSwap = EmuFsContentSwapEnabledByOverride(fsSwapOverride);

    if(g_bEmuFSContentSwap)
    {
        printf("EmuFS: LDT-less FS content-swap ENABLED "
               "(default; set CXBX_FS_SWAP=0 for legacy mode).\n");
    }
    else
    {
        printf("EmuFS: LDT-less FS content-swap DISABLED "
               "(CXBX_FS_SWAP=0 legacy mode).\n");
    }

    EmuInitLDT();
}

// ******************************************************************
// * func: EmuGenerateFS
// ******************************************************************
void EmuGenerateFS(Xbe::TLS* pTLS, void* pTLSData, std::uint32_t requested)
{
    // While this thread runs guest code its TEB stack fields hold KPCR/TLS
    // content, so the kernel cannot grow the stack on a guard-page fault (the
    // fault surfaces, the guard burns, and a deeper touch dies 0xC0000005
    // under the committed floor). Commit the whole reservation now, while the
    // host TIB is still authoritative, so growth is never needed. See
    // emu_stack_precommit.h.
    {
        SIZE_T Precommitted = EmuPrecommitThreadStack();
        if(Precommitted != 0)
        {
            // Include the resulting geometry: a title-sized reservation that
            // is too small for guest frames PLUS host wrapper frames shows up
            // here as a small span (NFS Underground exhausted a ~124 KiB
            // guest-thread stack inside a host-side VirtualQuery).
            NT_TIB* Tib = (NT_TIB*)NtCurrentTeb();
            printf("EmuFS (0x%lX): pre-committed 0x%lX stack bytes for guest code "
                   "(base=%p limit=%p reserve=0x%lX)\n",
                   (uint32)GetCurrentThreadId(), (uint32)Precommitted,
                   Tib->StackBase, Tib->StackLimit,
                   (uint32)((BYTE*)Tib->StackBase -
                            *(BYTE**)((BYTE*)Tib + 0xE0C)));
        }
    }

    auto& owner = CurrentEnvironment();
    if(owner.installed)
    {
        EmuCleanup("Guest thread environment already installed");
    }

    if(pTLS && pTLS->dwDataEndAddr < pTLS->dwDataStartAddr)
    {
        EmuCleanup("Invalid TLS range: start=0x%.08X end=0x%.08X", pTLS->dwDataStartAddr, pTLS->dwDataEndAddr);
    }
    const std::uint32_t copy = pTLS ? pTLS->dwDataEndAddr - pTLS->dwDataStartAddr : 0;
    const std::uint32_t zero = pTLS ? pTLS->dwSizeofZeroFill : 0;
    if(copy && !pTLSData)
    {
        EmuCleanup("TLS data is missing for non-empty TLS range");
    }
    printf("EmuFS (0x%lX): GenerateFS pTLS=0x%.8lX pTLSData=0x%.8lX copy=0x%.08X zero=0x%.08X\n",
           (uint32)GetCurrentThreadId(), (uint32)pTLS, (uint32)pTLSData, copy, zero);

    // Native XBE templates take precedence over a worker's requested size.
    // Without a template the guest starts with a zeroed block and indexes
    // backwards from its end through fs:[4].
    const auto layout = cxbx::kernel::GuestTlsLayout::Plan(copy, zero, copy || zero ? 0 : requested);
    if(!layout)
    {
        EmuCleanup("Invalid guest TLS size");
    }
    uint08* block = nullptr;
    std::uint32_t stackBase = 0;
    if(layout->bytes)
    {
        owner.tls.reset(new(std::nothrow) uint08[layout->bytes + 15]);
        if(!owner.tls)
        {
            EmuCleanup("Could not allocate guest TLS");
        }
        block = owner.tls.get() + layout->Padding(reinterpret_cast<std::uintptr_t>(owner.tls.get()));
        const auto address = reinterpret_cast<std::uint32_t>(block);
        if(!layout->Initialize({ block, layout->bytes }, { static_cast<const uint08*>(pTLSData), copy }, address))
        {
            EmuCleanup("Could not initialize guest TLS");
        }
        stackBase = address + layout->stackOffset;
    }
    if(pTLS && pTLS->dwTLSIndexAddr)
    {
        *reinterpret_cast<uint32*>(pTLS->dwTLSIndexAddr) = 0;
    }
    owner.thread.Tcb.TlsData = block;

    auto* process = &guestProcess;
    std::memcpy(reinterpret_cast<uint08*>(&owner.thread.Tcb) + ThreadProcessOffset, &process, sizeof(process));

    auto& pcr = owner.pcr;
    auto* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
    std::memcpy(&pcr.NtTib, tib, sizeof(NT_TIB));
    pcr.NtTib.Self = &pcr.NtTib;
    pcr.NtTib.StackBase = reinterpret_cast<void*>(stackBase);
    pcr.SelfPcr = &pcr;
    pcr.Prcb = &pcr.PrcbData;
    pcr.PrcbData.CurrentThread = &owner.thread.Tcb;

    const auto base = reinterpret_cast<uint32>(&pcr);
    owner.selector = EmuAllocateLDT(base, base + sizeof(pcr));
    owner.installed = true;
    if(!owner.selector)
    {
        printf("EmuFS (0x%lX): LDT unavailable; running without Xbox FS selector.\n", (uint32)GetCurrentThreadId());
        roles.host = ReadSlots();
        roles.guest = { base, reinterpret_cast<std::uint32_t>(pcr.Prcb),
                        roles.host.irqlOrThreadId & 0xffffff00u,
                        reinterpret_cast<std::uint32_t>(&owner.thread.Tcb), stackBase };
        // Content swap leaves the host TEB intact until explicit guest entry.
        // Legacy mode overlays the slots for the lifetime of the guest.
        swapActive = g_bEmuFSContentSwap;
        if(!swapActive)
        {
            auto overlay = roles.guest;
            overlay.irqlOrThreadId = roles.host.irqlOrThreadId;
            overlay.dpcActive = roles.host.dpcActive;
            WriteSlots(overlay);
        }
        return;
    }

    // In selector mode each TIB holds the other selector at offset 0x14
    // and its own guest flag at 0x16. Initialize both without entering guest FS.
    uint16 hostSelector{};
    __asm
        {
        mov ax, fs
        mov hostSelector, ax
        }
    owner.userPointer = __readfsdword(0x14);
    const auto highByte = owner.userPointer & 0xff000000u;
    pcr.NtTib.ArbitraryUserPointer = reinterpret_cast<void*>(highByte | 0x10000u | hostSelector);
    WriteFsDword(0x14, highByte | owner.selector);
}

void EmuCleanupFS()
{
    if(!environment)
    {
        return;
    }
    if(environment->installed)
    {
        if(environment->selector)
        {
            WriteFsDword(0x14, environment->userPointer);
            EmuDeallocateLDT(environment->selector);
        }
        else if(swapActive)
        {
            EmuFsSwapEnsureRole(false);
        }
        else
        {
            WriteSlots(roles.host);
        }
    }
    swapActive = false;
    roles = {};
    timing = {};
    guestStart = 0;
    EmuDeregisterCurrentThread();
    delete environment;
    environment = nullptr;
}
