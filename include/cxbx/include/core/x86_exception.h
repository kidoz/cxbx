// SPDX-License-Identifier: MIT
#pragma once

#include "x86_thread_context.h"

#include <array>
#include <span>

namespace cxbx
{
// Pointers in an Xbox exception record are guest addresses, even on a
// 64-bit host. The 32-bit context immediately follows the record.
struct X86ExceptionRecord
{
    std::uint32_t code, flags, nested, address, count;
    std::array<std::uint32_t, 15> information;

    static constexpr std::uint32_t AccessViolation = 0xc0000005;
    static constexpr std::uint32_t PrivilegedInstruction = 0xc0000096;
    static constexpr std::uint32_t Breakpoint = 0x80000003;
    static constexpr std::uint32_t SingleStep = 0x80000004;
};
static_assert(sizeof(X86ExceptionRecord) == 0x50);
static_assert(offsetof(X86ExceptionRecord, information) == 0x14);

// These buffers belong to the interrupted thread and are borrowed only
// for synchronous dispatch. An absent FXSAVE area has an empty span.
struct X86FloatingPoint
{
    std::uint32_t status, tag;
    std::span<std::uint8_t, 80> registers;
    std::span<std::uint8_t> fxSave;
};

struct X86Fault
{
    X86ExceptionRecord record;
    X86ThreadContext registers;
    std::uint32_t contextFlags;
    X86FloatingPoint floating;
};

enum class FaultStage
{
    FirstChance,
    EntryFilter
};

enum class FaultAction
{
    Resume,
    Search,
    Handle,
    ExitWorker
};

struct X86InstructionHandlers
{
    using Handler = bool (*)(X86Fault&);
    Handler privileged, portIo, physical, mmio, descriptor;

    // Both entry filters and first-chance faults use the same order. Only
    // emulated memory operations need to re-arm a pending single step.
    bool TryEmulate(X86Fault& fault, FaultStage stage, bool stepping) const
    {
        if(privileged(fault) || portIo(fault))
        {
            return true;
        }
        if(physical(fault) || mmio(fault))
        {
            if(stage == FaultStage::FirstChance && stepping)
            {
                fault.registers.EFlags |= 0x100;
            }
            return true;
        }
        return stage == FaultStage::FirstChance && descriptor(fault);
    }
};
} // namespace cxbx
