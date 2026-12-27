// SPDX-License-Identifier: GPL-2.0-or-later
#define POINTER_64 __ptr64
#include "mmio_fault.h"
#include "mmio_dispatch.h"
#include "x86_memory_operand.h"
#include "core/trace.h"
#include "runtime_options.h"
#include "win32/native_call.h"
#include <atomic>
#include <cstdio>

extern "C" bool EmuNv2aPerfEnabledC();
static std::atomic<ULONG> g_EmuPerfFaults{};

ULONG EmuTakeMmioFaultCount()
{
    return g_EmuPerfFaults.exchange(0);
}

// DSOUND submits voice parameters in bursts of absolute MOV stores,
// interleaved with loads from the caller's stack. Dispatch these stores in
// order without taking a Windows access violation for every register.
// Stay on the faulting code page and the current stack page. Other
// instructions and single-stepping continue through the normal handler.
static bool EmuTryApuVoiceBurst(cxbx::X86ThreadContext* Context, ULONG FaultAddress)
{
    constexpr ULONG VoicePage = EmuApuMmioBase + EmuApuVpBase;
    constexpr ULONG PageMask = 0xFFFFF000u;
    if((FaultAddress & PageMask) != VoicePage || (Context->EFlags & 0x100u) ||
       EmuMmioTraceEnabled())
    {
        return false;
    }

    const ULONG Start = Context->Eip;
    for(unsigned int i = 0; i < 16; ++i)
    {
        if((Context->Eip & PageMask) != (Start & PageMask) ||
           (Context->Eip & 0xFFFu) > 4096 - 10)
        {
            break;
        }
        const auto* Code = reinterpret_cast<const BYTE*>(Context->Eip);
        std::uint32_t Address = 0;
        std::uint32_t Length = 0;
        if(i && Code[0] == 0x8B)
        {
            const ULONG Register = (static_cast<ULONG>(Code[1]) >> 3u) & 7u;
            if(Register == 4 || !EmuDecodeModRmAddress(Context, Code, &Address, &Length) ||
               Address < Context->Esp || (Address & PageMask) != (Context->Esp & PageMask) ||
               (Address & 0xFFFu) > 4096 - sizeof(ULONG))
            {
                break;
            }
            ULONG Value = 0;
            memcpy(&Value, reinterpret_cast<const void*>(Address), sizeof(Value));
            EmuSetContextRegister(Context, Register, Value);
            Context->Eip += Length;
            continue;
        }

        ULONG Value = 0;
        if(Code[0] == 0xA3)
        {
            memcpy(&Address, Code + 1, sizeof(Address));
            Value = Context->Eax;
            Length = 5;
        }
        else if((Code[0] == 0x89 && (Code[1] & 0xC7u) == 5) ||
                (Code[0] == 0xC7 && Code[1] == 5))
        {
            memcpy(&Address, Code + 2, sizeof(Address));
            if(Code[0] == 0x89)
            {
                Value = EmuContextRegister(Context, (static_cast<ULONG>(Code[1]) >> 3u) & 7u);
                Length = 6;
            }
            else
            {
                memcpy(&Value, Code + 6, sizeof(Value));
                Length = 10;
            }
        }
        else
        {
            break;
        }
        if((Address & (PageMask | 3u)) != VoicePage || (!i && Address != FaultAddress))
        {
            break;
        }
        EmuWriteMmio(Address, 4, Value);
        Context->Eip += Length;
    }
    return Context->Eip != Start;
}

bool EmuTryEmulateMmioAccess(cxbx::X86Fault& fault)
{
    if(fault.record.code != cxbx::X86ExceptionRecord::AccessViolation ||
       fault.record.count < 2)
    {
        return false;
    }

    ULONG AccessType = (ULONG)fault.record.information[0];
    ULONG FaultAddress = (ULONG)fault.record.information[1];
    if(!EmuIsMmioAddress(FaultAddress) && !EmuIsStubMmioAddress(FaultAddress))
    {
        return false;
    }

    if(EmuNv2aPerfEnabledC())
    {
        ++g_EmuPerfFaults;
    }

    const auto emulate = [&]
    {
        BYTE* Instruction = (BYTE*)fault.registers.Eip;

        if(cxbx::runtime::Current().profile.soulCalibur && AccessType == 1 && EmuTryApuVoiceBurst(&fault.registers, FaultAddress))
        {
            return true;
        }

        // F3 A5 / F3 A4 = rep movsd/movsb with either side in MMIO space: a
        // block transfer to or from a device aperture (EvolutionX's network
        // stack seeds the NIC at 0xFEF00000 with a 0x100-dword rep movsd).
        // Route each element through the MMIO dispatchers.
        if(Instruction[0] == 0xF3 && (Instruction[1] == 0xA5 || Instruction[1] == 0xA4) &&
           (FaultAddress == fault.registers.Edi || FaultAddress == fault.registers.Esi))
        {
            ULONG Size = Instruction[1] == 0xA5 ? 4 : 1;
            LONG Step = (fault.registers.EFlags & 0x400u) != 0 ? -(LONG)Size : (LONG)Size;
            ULONG Count = fault.registers.Ecx;

            for(ULONG i = 0; i < Count; i++)
            {
                ULONG Value;
                if(EmuIsMmioAddress(fault.registers.Esi) ||
                   EmuIsStubMmioAddress(fault.registers.Esi))
                {
                    Value = EmuReadMmio(fault.registers.Esi, Size);
                }
                else
                {
                    Value = Size == 4 ? *(ULONG*)fault.registers.Esi
                                      : *(BYTE*)fault.registers.Esi;
                }

                if(EmuIsMmioAddress(fault.registers.Edi) ||
                   EmuIsStubMmioAddress(fault.registers.Edi))
                {
                    EmuWriteMmio(fault.registers.Edi, Size, Value);
                }
                else if(Size == 4)
                {
                    *(ULONG*)fault.registers.Edi = Value;
                }
                else
                {
                    *(BYTE*)fault.registers.Edi = (BYTE)Value;
                }

                fault.registers.Esi += Step;
                fault.registers.Edi += Step;
            }

            fault.registers.Ecx = 0;
            fault.registers.Eip += 2;

            printf("Emu (0x%X): Emulated MMIO rep movs%c dst=0x%.08lX src=0x%.08lX count 0x%lX.\n",
                   cxbx::trace::HostThreadId(), Size == 4 ? 'd' : 'b',
                   fault.registers.Edi - Count * Step,
                   fault.registers.Esi - Count * Step, Count);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0xA1 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            fault.registers.Eax = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 5;

            if(EmuMmioTraceEnabled())
            {
                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
                    fflush(stdout);
                }
            }

            return true;
        }

        // 0xA0 = mov AL, moffs8 : 8-bit read from an absolute address (used by the
        // VGA/CRTC access in nxdk pbkit, e.g. reading PRMCIO 0xFD6013D5).
        if(AccessType == 0 && Instruction[0] == 0xA0 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            ULONG Value = EmuReadMmio(FaultAddress, 1);
            fault.registers.Eax = (fault.registers.Eax & ~0xFFul) | (Value & 0xFFu);
            fault.registers.Eip += 5;

            printf("Emu (0x%X): Emulated MMIO byte read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        // 0x66 0xA1 = mov AX, moffs16 : 16-bit read from an absolute address (what
        // a C `uint16_t` volatile load of a fixed MMIO address compiles to, e.g.
        // reading an AC97 channel status register at 0xFEC00116).
        if(AccessType == 0 && Instruction[0] == 0x66 && Instruction[1] == 0xA1 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = EmuReadMmio(FaultAddress, 2);
            fault.registers.Eax = (fault.registers.Eax & ~0xFFFFul) | (Value & 0xFFFFu);
            fault.registers.Eip += 6;

            printf("Emu (0x%X): Emulated MMIO word read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 4);
                EmuSetContextRegister(&fault.registers, (static_cast<unsigned>(Instruction[1]) >> 3u) & 7u, Value);
                fault.registers.Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x66 && Instruction[1] == 0x8B)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 2);
                EmuSetContextWordRegister(&fault.registers, (static_cast<unsigned>(Instruction[2]) >> 3u) & 7u, (WORD)Value);
                fault.registers.Eip += 1 + OperandLength;

                printf("Emu (0x%X): Emulated MMIO word read 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        // 0x0F 0xB6/0xB7 /r = movzx r32, r/m8|r/m16 : zero-extended narrow read
        // (what a C `uint16_t` volatile load into a wider variable compiles to,
        // e.g. the DSOUND ISR reading an AC97 channel status word at 0xFEC00116).
        if(AccessType == 0 && Instruction[0] == 0x0F &&
           (Instruction[1] == 0xB6 || Instruction[1] == 0xB7))
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Size = Instruction[1] == 0xB6 ? 1 : 2;
                ULONG Value = EmuReadMmio(FaultAddress, Size);
                EmuSetContextRegister(&fault.registers, (static_cast<unsigned>(Instruction[2]) >> 3u) & 7u, Value);
                fault.registers.Eip += 1 + OperandLength;

                printf("Emu (0x%X): Emulated MMIO movzx %s read 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), Size == 1 ? "byte" : "word", FaultAddress);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x01 &&
           fault.registers.Ecx == FaultAddress)
        {
            fault.registers.Eax = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 2;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x08 &&
           fault.registers.Eax == FaultAddress)
        {
            fault.registers.Ecx = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 2;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x00 &&
           fault.registers.Eax == FaultAddress)
        {
            fault.registers.Eax = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 2;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8A)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuReadMmio(FaultAddress, 1);
                EmuSetContextByteRegister(&fault.registers, (static_cast<unsigned>(Instruction[1]) >> 3u) & 7u, (BYTE)Value);
                fault.registers.Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO byte read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0x0F && Instruction[1] == 0xB6 &&
           (Instruction[2] & 0xC7u) == 0x40 &&
           fault.registers.Eax + (LONG)(CHAR)Instruction[3] == FaultAddress)
        {
            EmuSetContextRegister(&fault.registers, (static_cast<unsigned>(Instruction[2]) >> 3u) & 7u,
                                  EmuReadMmio(FaultAddress, 1));
            fault.registers.Eip += 4;

            printf("Emu (0x%X): Emulated MMIO byte read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x82 &&
           fault.registers.Edx + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            fault.registers.Eax = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 6;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x92 &&
           fault.registers.Edx + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            fault.registers.Edx = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 6;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0x8B && Instruction[1] == 0x87 &&
           fault.registers.Edi + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            fault.registers.Eax = EmuReadMmio(FaultAddress, 4);
            fault.registers.Eip += 6;

            printf("Emu (0x%X): Emulated MMIO read 0x%.08lX.\n", cxbx::trace::HostThreadId(), FaultAddress);
            fflush(stdout);

            return true;
        }

        if(AccessType == 0 && Instruction[0] == 0xF7 && (Instruction[1] & 0x38u) == 0)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = *(ULONG*)&Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4);
                EmuSetTestFlags(&fault.registers, Value & Immediate, 0x80000000);
                fault.registers.Eip += OperandLength + 4;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO test 0x%.08lX & 0x%.08lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Immediate);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && Instruction[0] == 0xF6 && (Instruction[1] & 0x38u) == 0)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 1);
                EmuSetTestFlags(&fault.registers, (Value & Immediate) & 0xFFu, 0x80);
                fault.registers.Eip += OperandLength + 1;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO byte test 0x%.08lX & 0x%.02lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Immediate);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 0 && IsRegisterMemoryTestOrCompare(Instruction[0]))
        {
            return EmulateRegisterMemoryFlags(&fault.registers, Instruction, FaultAddress, MemorySpace::Mmio);
        }

        if(AccessType == 0 && Instruction[0] == 0x83 && (Instruction[1] & 0x38u) == 0x38)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Left = EmuReadMmio(FaultAddress, 4);
                ULONG Right = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                const ULONG CompareEip = fault.registers.Eip;
                EmuSetSubtractFlags(&fault.registers, Left, Right, Left - Right, 0x80000000);
                fault.registers.Eip += OperandLength + 1;

                if(!cxbx::trace::CompactMmioCompare(CompareEip, FaultAddress, Left, Right))
                {
                    printf("Emu (0x%X): Emulated MMIO compare 0x%.08lX with 0x%.08lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Right);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xA3 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 4, fault.registers.Eax);
            fault.registers.Eip += 5;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, static_cast<ULONG>(fault.registers.Eax));
                fflush(stdout);
            }

            return true;
        }

        // 0xA2 = mov moffs8, AL : 8-bit store to an absolute address (used by the
        // video-DAC / gamma-ramp writes, e.g. XVideoSetGammaRamp to PRMDIO).
        if(AccessType == 1 && Instruction[0] == 0xA2 && *(ULONG*)&Instruction[1] == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 1, fault.registers.Eax & 0xFFu);
            fault.registers.Eip += 5;

            printf("Emu (0x%X): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                   cxbx::trace::HostThreadId(), FaultAddress, static_cast<ULONG>(fault.registers.Eax) & 0xFFu);
            fflush(stdout);

            return true;
        }

        // 0x66 0xA3 = mov moffs16, AX : 16-bit store to an absolute address (what a
        // C `uint16_t` volatile store of a register value to a fixed MMIO address
        // compiles to; the write counterpart of the 0x66 0xA1 read above).
        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0xA3 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = fault.registers.Eax & 0xFFFFu;
            EmuWriteMmio(FaultAddress, 2, Value);
            fault.registers.Eip += 6;

            printf("Emu (0x%X): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                   cxbx::trace::HostThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0x89 && Instruction[1] == 0x01 &&
           fault.registers.Ecx == FaultAddress)
        {
            EmuWriteMmio(FaultAddress, 4, fault.registers.Eax);
            fault.registers.Eip += 2;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, static_cast<ULONG>(fault.registers.Eax));
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x01 &&
           fault.registers.Ecx == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[2];
            EmuWriteMmio(FaultAddress, 4, Value);
            fault.registers.Eip += 6;

            if(EmuMmioTraceEnabled())
            {
                printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Value);
                fflush(stdout);
            }

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0x89)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextRegister(&fault.registers, (static_cast<unsigned>(Instruction[1]) >> 3u) & 7u);
                EmuWriteMmio(FaultAddress, 4, Value);
                fault.registers.Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0x89)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextWordRegister(&fault.registers, (static_cast<unsigned>(Instruction[2]) >> 3u) & 7u);
                EmuWriteMmio(FaultAddress, 2, Value);
                fault.registers.Eip += 1 + OperandLength;

                printf("Emu (0x%X): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x88)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = EmuContextByteRegister(&fault.registers, (static_cast<unsigned>(Instruction[1]) >> 3u) & 7u);
                EmuWriteMmio(FaultAddress, 1, Value);
                fault.registers.Eip += OperandLength;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0x66 && Instruction[1] == 0xC7 &&
           (Instruction[2] & 0x38u) == 0)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction + 1, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(WORD*)&Instruction[1 + OperandLength];
                EmuWriteMmio(FaultAddress, 2, Value);
                fault.registers.Eip += 1 + OperandLength + 2;

                printf("Emu (0x%X): Emulated MMIO word write 0x%.08lX = 0x%.04lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 &&
           (Instruction[1] & 0x38u) == 0)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = *(ULONG*)&Instruction[OperandLength];
                EmuWriteMmio(FaultAddress, 4, Value);
                fault.registers.Eip += OperandLength + 4;

                if(EmuMmioTraceEnabled())
                {
                    printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                           cxbx::trace::HostThreadId(), FaultAddress, Value);
                    fflush(stdout);
                }

                return true;
            }
        }

        // 0x81 /1 = or r/m32, imm32. Network initialization uses this form
        // for read-modify-write updates to fixed NVNET registers.
        if(AccessType == 1 && Instruction[0] == 0x81 &&
           (Instruction[1] & 0x38u) == 0x08)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = *(ULONG*)&Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4) | Immediate;
                EmuWriteMmio(FaultAddress, 4, Value);
                EmuSetTestFlags(&fault.registers, Value, 0x80000000);
                fault.registers.Eip += OperandLength + 4;

                printf("Emu (0x%X): Emulated MMIO or 0x%.08lX with 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        // 0x83 /1 = or r/m32, sign-extended imm8.
        if(AccessType == 1 && Instruction[0] == 0x83 &&
           (Instruction[1] & 0x38u) == 0x08)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Immediate = (ULONG)(LONG)(CHAR)Instruction[OperandLength];
                ULONG Value = EmuReadMmio(FaultAddress, 4) | Immediate;
                EmuWriteMmio(FaultAddress, 4, Value);
                EmuSetTestFlags(&fault.registers, Value, 0x80000000);
                fault.registers.Eip += OperandLength + 1;

                printf("Emu (0x%X): Emulated MMIO or 0x%.08lX with 0x%.08lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Immediate);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC6 &&
           (Instruction[1] & 0x38u) == 0)
        {
            std::uint32_t Address = 0;
            std::uint32_t OperandLength = 0;

            if(EmuDecodeModRmAddress(&fault.registers, Instruction, &Address, &OperandLength) &&
               Address == FaultAddress)
            {
                ULONG Value = Instruction[OperandLength];
                EmuWriteMmio(FaultAddress, 1, Value);
                fault.registers.Eip += OperandLength + 1;

                printf("Emu (0x%X): Emulated MMIO byte write 0x%.08lX = 0x%.02lX.\n",
                       cxbx::trace::HostThreadId(), FaultAddress, Value);
                fflush(stdout);

                return true;
            }
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x05 &&
           *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[6];
            EmuWriteMmio(FaultAddress, 4, Value);
            fault.registers.Eip += 10;

            printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                   cxbx::trace::HostThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        if(AccessType == 1 && Instruction[0] == 0xC7 && Instruction[1] == 0x87 &&
           fault.registers.Edi + *(ULONG*)&Instruction[2] == FaultAddress)
        {
            ULONG Value = *(ULONG*)&Instruction[6];
            EmuWriteMmio(FaultAddress, 4, Value);
            fault.registers.Eip += 10;

            printf("Emu (0x%X): Emulated MMIO write 0x%.08lX = 0x%.08lX.\n",
                   cxbx::trace::HostThreadId(), FaultAddress, Value);
            fflush(stdout);

            return true;
        }

        // Nothing above decoded this access. An unemulated MMIO instruction is
        // fatal -- the fault propagates and, with no guest handler, kills the
        // process -- so name it instead of leaving a bare 0xC0000005 to triage.
        // (EvolutionX died ~23 s in on exactly one such instruction.)
        {
            static std::atomic<LONG> UnhandledCount{};
            if(++UnhandledCount <= 16)
            {
                printf("Emu (0x%X): *UNEMULATED MMIO* eip=0x%.08lX addr=0x%.08lX %s "
                       "bytes=%.02X %.02X %.02X %.02X %.02X %.02X %.02X %.02X\n",
                       cxbx::trace::HostThreadId(), (ULONG)fault.registers.Eip, FaultAddress,
                       AccessType == 1 ? "write" : "read",
                       Instruction[0], Instruction[1], Instruction[2], Instruction[3],
                       Instruction[4], Instruction[5], Instruction[6], Instruction[7]);
                fflush(stdout);
            }
        }
        return false;
    };
    return cxbx::platform::NativeCallOr(false, emulate);
}
