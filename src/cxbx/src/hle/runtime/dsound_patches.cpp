// SPDX-License-Identifier: GPL-2.0-or-later
#define POINTER_64 __ptr64
#include "dsound_patches.h"
#include "guest_memory_range.h"
#include "image_section.h"
#include "core/trace.h"
#include <windows.h>
#include <cstdio>
#include <cstring>

// The XDK DSOUND library accounts APU-heap usage through a pointer global that
// the audio-processor init would set on real hardware; in this HLE it stays
// NULL, so DSOUND's `mov eax,[global] / mov ecx,[ebx+8] / add [eax],ecx`
// accounting faults on the first sound-buffer allocation. Three titles have
// now hit the identical compiler-generated site (FCEUltra 0x0010C1D7, z26x
// 0x0017502F, NestopiaX 1.3): find every occurrence of the pattern in the
// image and rewrite it to bump a scratch counter instead, leaving the
// accounting a harmless no-op.
void EmuInstallDsoundApuAccountingPatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
    {
        return;
    }

    // A1 ?? ?? ?? ?? 8B (4B|4E) 08 (01|29) 08 : mov eax,[global] /
    // mov ecx,[ebx+8 or esi+8] / add-or-sub [eax],ecx. The alloc side uses
    // add (seen via ebx on FCEUltra/z26x/NestopiaX 1.3); the FREE side uses
    // sub via esi (seen on NestopiaX 1.0's CMcpxGPDspManager teardown after
    // GP-DSP init fails against the APU model). The ?? dword is the
    // per-title accounting global; it stays NULL because the DSP-heap init
    // that would set it never succeeds under the HLE.
    const uint08 Head = 0xA1;
    static uint32 s_ApuScratchCounters[4];
    int Patched = 0;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    cxbx::kernel::ReadableImageScan scan(Base, End, 10);
    while(const uint32 Address = scan.Next())
    {
        const uint08* p = (const uint08*)Address;
        if(p[0] != Head ||
           p[5] != 0x8B || (p[6] != 0x4B && p[6] != 0x4E) || p[7] != 0x08 ||
           (p[8] != 0x01 && p[8] != 0x29) || p[9] != 0x08)
        {
            continue;
        }

        // The loaded global must live inside the image and still be NULL
        // (never initialised) -- both true only for the DSOUND counter.
        uint32 GlobalAddr = *(uint32*)(Address + 1);
        if(GlobalAddr < Base || GlobalAddr + 4 > End || *(uint32*)GlobalAddr != 0)
        {
            continue;
        }

        // mov ecx,[reg+8] ; add-or-sub [&scratch],ecx ; nop
        // (preserves the original register and add/sub opcode)
        uint08 Patch[10] = { 0x8B, p[6], 0x08, p[8], 0x0D, 0, 0, 0, 0, 0x90 };
        *(uint32*)&Patch[5] = (uint32)(uintptr_t)&s_ApuScratchCounters[Patched];
        EmuWriteBytes(Address, Patch, sizeof(Patch));
        printf("Emu (0x%X): DSOUND APU accounting (0x%.08lX, %s, global 0x%.08lX) redirected to scratch.\n",
               cxbx::trace::HostThreadId(), Address, (p[8] == 0x01) ? "add" : "sub", GlobalAddr);
        if(++Patched == 4)
        {
            break;
        }
    }

    if(Patched != 0)
    {
        fflush(stdout);
    }
}

extern "C" ULONG g_EmuDsoundSingletonAddress; // defined below the patch

// The XDK DSOUND ~CMcpxAPU destructor tears the audio core down: Terminate,
// KeDisconnectInterrupt(m_Interrupt), timer/DPC cancel, shutdown-notification
// deregistration and the ~CMcpxCore chain. Titles that over-release the
// DirectSound refcount under emulation (NestopiaX 1.3's splash->menu audio
// switch) run this while their stream threads still use the core: the APU
// interrupt stays disconnected forever, so no voice completion can ever be
// delivered and every later voice stop hangs. Same philosophy as the 5849
// DSOUND singleton and the context-release patch above: the APU core is
// immortal under the HLE -- locate the destructor by its (reloc-wildcarded)
// entry and neutralise it to `ret`.
void EmuInstallDsoundApuDestructorPatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
    {
        return;
    }

    // 53 55 56 8B F1 57 / C7 06 <vt> / C7 46 08 <vt> / E8 <Terminate> /
    // 83 3D <m_Interrupt+c> 00 / 74 12 / 68 <m_Interrupt> / FF 15 <imp> /
    // 83 25 <m_Interrupt+c> 00
    const uint32 PatternLength = 0x33;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    cxbx::kernel::ReadableImageScan scan(Base, End, PatternLength);
    while(const uint32 Address = scan.Next())
    {
        const uint08* p = (const uint08*)Address;
        if(p[0x00] != 0x53 || p[0x01] != 0x55 || p[0x02] != 0x56 ||
           p[0x03] != 0x8B || p[0x04] != 0xF1 || p[0x05] != 0x57 ||
           p[0x06] != 0xC7 || p[0x07] != 0x06 ||
           p[0x0C] != 0xC7 || p[0x0D] != 0x46 || p[0x0E] != 0x08 ||
           p[0x13] != 0xE8 ||
           p[0x18] != 0x83 || p[0x19] != 0x3D ||
           p[0x1E] != 0x00 || p[0x1F] != 0x74 || p[0x20] != 0x12 ||
           p[0x21] != 0x68 ||
           p[0x26] != 0xFF || p[0x27] != 0x15 ||
           p[0x2C] != 0x83 || p[0x2D] != 0x25 || p[0x32] != 0x00)
        {
            continue;
        }

        // The connected-check, the disconnect argument and the flag clear all
        // reference the one static KINTERRUPT object.
        uint32 InterruptFlag = *(uint32*)(p + 0x1A);
        uint32 InterruptBase = *(uint32*)(p + 0x22);
        uint32 InterruptClear = *(uint32*)(p + 0x2E);
        if(InterruptBase < Base || InterruptBase >= End)
        {
            continue;
        }
        if(InterruptFlag - InterruptBase > 0x100 || InterruptClear - InterruptBase > 0x100)
        {
            continue;
        }

        const uint08 Patch[1] = { 0xC3 }; // thiscall, no args: plain ret
        EmuWriteBytes(Address, Patch, sizeof(Patch));

        // CDirectSound::m_pDirectSound sits 0x58 before the KINTERRUPT static
        // in the 5933 dsound data layout. The final Release NULLs it, making
        // the next DirectSoundCreate build a SECOND core whose interrupt then
        // services different voice lists than existing buffers live on; the
        // keep-alive in the timer thread restores the pointer so the create
        // path's own singleton branch reuses the original instance.
        g_EmuDsoundSingletonAddress = InterruptBase - 0x58;

        printf("Emu (0x%X): DSOUND ~CMcpxAPU (0x%.08lX, interrupt 0x%.08lX, singleton 0x%.08lX) neutralised.\n",
               cxbx::trace::HostThreadId(), Address, InterruptBase, g_EmuDsoundSingletonAddress);

        // ~CDirectSound clears m_pDirectSound and releases the core's members
        // -- the whole multi-instance divergence (a fresh core whose interrupt
        // services different voice lists than existing buffers live on), and
        // resurrecting a partially-destroyed core crashes deferred-command
        // servicing. Locate the destructor by the singleton-clear it contains
        // (entry = clear - 9: 56 8B F1 C7 06 <vt> 83 25 <m_pDirectSound> 00)
        // and neutralise the entire function so the singleton stays fully
        // alive; DirectSoundCreate's own AddRef branch then reuses it.
        const uint08 ClearPattern[7] = {
            0x83, 0x25,
            (uint08)(g_EmuDsoundSingletonAddress),
            (uint08)(g_EmuDsoundSingletonAddress >> 8u),
            (uint08)(g_EmuDsoundSingletonAddress >> 16u),
            (uint08)(g_EmuDsoundSingletonAddress >> 24u),
            0x00
        };
        cxbx::kernel::ReadableImageScan clearScan(Base, End, 9 + sizeof(ClearPattern));
        while(const uint32 entryAddress = clearScan.Next())
        {
            const uint32 Clear = entryAddress + 9;
            if(memcmp((const void*)Clear, ClearPattern, sizeof(ClearPattern)) != 0)
            {
                continue;
            }

            const uint08* Entry = (const uint08*)(Clear - 9);
            if(Entry[0] != 0x56 || Entry[1] != 0x8B || Entry[2] != 0xF1 ||
               Entry[3] != 0xC7 || Entry[4] != 0x06)
            {
                continue;
            }

            const uint08 Ret[1] = { 0xC3 }; // thiscall, no args
            EmuWriteBytes(Clear - 9, Ret, sizeof(Ret));
            printf("Emu (0x%X): DSOUND ~CDirectSound (0x%.08lX) neutralised.\n",
                   cxbx::trace::HostThreadId(), Clear - 9);
            break;
        }

        fflush(stdout);
        return;
    }
}

// See EmuInstallDsoundApuDestructorPatch: the guest CDirectSound singleton
// pointer, kept alive across over-releases so DirectSoundCreate always
// returns the original core.
extern "C" ULONG g_EmuDsoundSingletonAddress = 0;

extern "C" void EmuDsoundSingletonKeepAlive()
{
    static ULONG Remembered = 0;

    if(g_EmuDsoundSingletonAddress == 0 ||
       !EmuIsWritableMemoryRange((void*)g_EmuDsoundSingletonAddress, 4))
    {
        return;
    }

    ULONG Current = *(ULONG*)g_EmuDsoundSingletonAddress;
    if(Current != 0)
    {
        Remembered = Current;
        return;
    }

    if(Remembered == 0 || !EmuIsReadableMemoryRange((void*)Remembered, 4))
    {
        return;
    }

    *(ULONG*)g_EmuDsoundSingletonAddress = Remembered;
    printf("Emu (0x%X): DSOUND singleton pointer restored (0x%.08lX).\n",
           cxbx::trace::HostThreadId(), Remembered);
    fflush(stdout);
}

// Location of the XDK DSOUND MCPX_ALLOC_CONTEXT table (m_ctxMemory) when the
// context-release scan below matched: entry[3].virt (+0x30) is the APU voice
// structure array (256 voices x 128 bytes) the voice-event model sweeps.
extern "C" ULONG g_EmuDsoundApuContextTable = 0;

// The XDK DSOUND ~CMcpxCore destructor PhysicalFree()s and zeroes the static
// MCPX_ALLOC_CONTEXT table (m_ctxMemory) -- including the APU voice-structure
// array pointer the whole voice engine reads (e.g. CMcpxVoiceClient::SetFilter
// indexes [m_ctxMemory[3].virt + voice*128]). Titles that tear DirectSound
// down and re-create it while a stream thread is still running (NestopiaX 1.3
// switching splash music -> menu music/XMV) leave that thread dereferencing
// the zeroed pointer for the whole (emulation-slow) re-init window -> AV at
// guest SetFilter. On the HLE there is no hardware owning that memory, so the
// bounded fix is the same idea as the committed 5849 DSOUND singleton: never
// release the APU allocation contexts. Locate the destructor's free+zero loop
// by pattern and jump over it (entering after its `push ebx` so the stack
// stays balanced); the next CMcpxCore::Initialize simply refills the same
// contexts via AllocateContext.
void EmuInstallDsoundApuContextReleasePatch(Xbe::Header* pXbeHeader)
{
    if(pXbeHeader->dwBaseAddr != 0x00010000)
    {
        return;
    }

    // 33 FF 53 / 39 AF <base+0xC> / 74 16 / 8D 9F <base> / 8B 03 3B C5 74 10 /
    // 50 E8 <rel32> / 89 2B EB 06 / 89 AF <base> / 89 AF <base+4> /
    // 89 AF <base+8> / 83 C7 10 / 81 FF 00 01 00 00 / 72 C5
    const uint32 PatternLength = 0x3E;

    uint32 Base = pXbeHeader->dwBaseAddr;
    uint32 End = Base + pXbeHeader->dwSizeofImage;
    cxbx::kernel::ReadableImageScan scan(Base, End, PatternLength);
    while(const uint32 Address = scan.Next())
    {
        const uint08* p = (const uint08*)Address;
        if(p[0x00] != 0x33 || p[0x01] != 0xFF || p[0x02] != 0x53 ||
           p[0x03] != 0x39 || p[0x04] != 0xAF ||
           p[0x09] != 0x74 || p[0x0A] != 0x16 ||
           p[0x0B] != 0x8D || p[0x0C] != 0x9F ||
           p[0x11] != 0x8B || p[0x12] != 0x03 ||
           p[0x13] != 0x3B || p[0x14] != 0xC5 ||
           p[0x15] != 0x74 || p[0x16] != 0x10 ||
           p[0x17] != 0x50 || p[0x18] != 0xE8 ||
           p[0x1D] != 0x89 || p[0x1E] != 0x2B ||
           p[0x1F] != 0xEB || p[0x20] != 0x06 ||
           p[0x21] != 0x89 || p[0x22] != 0xAF ||
           p[0x27] != 0x89 || p[0x28] != 0xAF ||
           p[0x2D] != 0x89 || p[0x2E] != 0xAF ||
           p[0x33] != 0x83 || p[0x34] != 0xC7 || p[0x35] != 0x10 ||
           p[0x36] != 0x81 || p[0x37] != 0xFF ||
           *(uint32*)(p + 0x38) != 0x00000100 ||
           p[0x3C] != 0x72 || p[0x3D] != 0xC5)
        {
            continue;
        }

        // The four displacements must reference one in-image context table.
        uint32 CtxBase = *(uint32*)(p + 0x0D);
        if(CtxBase < Base || CtxBase + 0x100 > End)
        {
            continue;
        }
        if(*(uint32*)(p + 0x05) != CtxBase + 0xC ||
           *(uint32*)(p + 0x23) != CtxBase ||
           *(uint32*)(p + 0x29) != CtxBase + 4 ||
           *(uint32*)(p + 0x2F) != CtxBase + 8)
        {
            continue;
        }

        // jmp +0x39: from after `push ebx` straight past the loop's `jb`.
        const uint08 Patch[2] = { 0xEB, 0x39 };
        EmuWriteBytes(Address + 0x03, Patch, sizeof(Patch));
        g_EmuDsoundApuContextTable = CtxBase;
        printf("Emu (0x%X): DSOUND APU context release (0x%.08lX, table 0x%.08lX) neutralised.\n",
               cxbx::trace::HostThreadId(), Address, CtxBase);
        fflush(stdout);
        return; // one table per DSOUND; first unique match wins
    }
}
