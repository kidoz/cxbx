// SPDX-License-Identifier: MIT
#include "x86_memory_operand.h"

#ifdef _WIN32
#include "win32/x86_context.h"
#endif

#include <cstring>

namespace
{
using namespace cxbx;

bool TestRegisters()
{
    X86ThreadContext cpu{};
    for(unsigned index = 0; index < 8; ++index)
    {
        EmuSetContextRegister(&cpu, index, 0x12340000 + index);
        EmuSetContextWordRegister(&cpu, index, 0x7700 + index);
        if(EmuContextRegister(&cpu, index) != 0x12347700 + index ||
           EmuContextWordRegister(&cpu, index) != 0x7700 + index)
        {
            return false;
        }
    }
    for(unsigned index = 0; index < 8; ++index)
    {
        EmuSetContextByteRegister(&cpu, index, 0x80 + index);
        if(EmuContextByteRegister(&cpu, index) != 0x80 + index)
        {
            return false;
        }
    }
    return cpu.Eax == 0x12348480 && cpu.Ecx == 0x12348581 && cpu.Edx == 0x12348682 &&
           cpu.Ebx == 0x12348783 && cpu.Esp == 0x12347704 && cpu.Ebp == 0x12347705 &&
           cpu.Esi == 0x12347706 && cpu.Edi == 0x12347707;
}

bool TestOperands()
{
    X86ThreadContext cpu{};
    cpu.Ecx = 3;
    cpu.Ebx = 0x1000;
    cpu.Esp = 0x2000;
    const auto decode = [&](std::array<std::uint8_t, 7> bytes, std::uint32_t expected, std::uint32_t size)
    {
        std::uint32_t address{}, length{};
        return EmuDecodeModRmAddress(&cpu, bytes.data(), &address, &length) == (size != 0) &&
               address == expected && length == size;
    };
    return decode({ 0x8b, 0xc3 }, 0, 0) && decode({ 0x8b, 0x03 }, 0x1000, 2) &&
           decode({ 0x8b, 0x05, 0x78, 0x56, 0x34, 0x12 }, 0x12345678, 6) &&
           decode({ 0x8b, 0x44, 0x8b, 0xf0 }, 0xffc, 4) &&
           decode({ 0x8b, 0x04, 0x24 }, 0x2000, 3) &&
           decode({ 0x8b, 0x04, 0x4d, 0xfc, 0xff, 0xff, 0xff }, 2, 7) &&
           decode({ 0x8b, 0x83, 0x23, 0x01, 0, 0 }, 0x1123, 6);
}

bool TestFlags()
{
    X86ThreadContext cpu{};
    cpu.EFlags = 0x302;
    EmuApplyMemoryFlags(&cpu, 0x39, 0, 1);
    if(cpu.EFlags != 0x397)
    {
        return false;
    }
    EmuApplyMemoryFlags(&cpu, 0x3b, 0, 1);
    if(cpu.EFlags != 0x302)
    {
        return false;
    }
    EmuApplyMemoryFlags(&cpu, 0x85, 0x80, 1);
    if(cpu.EFlags != 0x346)
    {
        return false;
    }
    EmuSetSubtractFlags(&cpu, 0x80, 1, 0x7f, 0x80);
    return cpu.EFlags == 0xb12;
}

bool TestFloatingPoint()
{
    std::array<std::uint8_t, 80> stack{};
    std::array<std::uint8_t, 512> extended{};
    X86FloatingPoint floating{ 0, 0xffff, stack, extended };
    std::uint8_t xmm[16]{};
    extended[160 + 7 * 16] = 42;
    extended[160 + 7 * 16 + 15] = 43;
    if(!EmuReadContextXmmRegister(floating, 7, xmm) || xmm[0] != 42 || xmm[15] != 43 ||
       EmuReadContextXmmRegister(floating, 8, xmm))
    {
        return false;
    }
    // Push 1.0, then negative zero, into the x87 and FXSAVE images.
    if(!EmuPushContextFloat32(floating, 0x3f800000) || !EmuPushContextFloat32(floating, 0x80000000) ||
       floating.status != 0x3000 || floating.tag != 0x1fff || extended[4] != 0xc0 ||
       stack[9] != 0x80 || stack[17] != 0x80 || stack[18] != 0xff || stack[19] != 0x3f ||
       std::memcmp(stack.data(), extended.data() + 32, 10) ||
       std::memcmp(stack.data() + 10, extended.data() + 48, 10))
    {
        return false;
    }
    const auto saved = extended;
    floating.fxSave = {};
    return !EmuReadContextXmmRegister(floating, 0, xmm) && EmuPushContextFloat32(floating, 0x7f800000) &&
           stack[8] == 0xff && stack[9] == 0x7f && extended == saved;
}

template <unsigned Id>
bool Visit(X86Fault& fault)
{
    fault.registers.Eax = fault.registers.Eax * 10 + Id;
    return fault.record.code == Id;
}

bool TestDispatch()
{
    constexpr X86InstructionHandlers handlers{ Visit<1>, Visit<2>, Visit<3>, Visit<4>, Visit<5> };
    constexpr std::array<unsigned, 6> order{ 12345, 1, 12, 123, 1234, 12345 };
    std::array<std::uint8_t, 80> stack{};
    for(auto stage : { FaultStage::FirstChance, FaultStage::EntryFilter })
    {
        for(unsigned id = 0; id < order.size(); ++id)
        {
            X86Fault fault{ {}, {}, 0, { 0, 0, stack, {} } };
            fault.record.code = id;
            const bool first = stage == FaultStage::FirstChance;
            const bool handled = handlers.TryEmulate(fault, stage, true);
            if(handled != (id && (first || id != 5)) ||
               fault.registers.Eax != (!first && (id == 5 || !id) ? 1234 : order[id]) ||
               fault.registers.EFlags != (first && (id == 3 || id == 4) ? 0x100u : 0u))
            {
                return false;
            }
        }
    }
    return true;
}

#ifdef _WIN32
bool TestNativeContext()
{
    platform::NativeX86Context native{};
    native.Eip = 0x10000;
    native.Esp = 0x1234;
    native.SegCs = 0x23;
    native.Dr0 = 0xfeed;
    native.ContextFlags = 0x10003;
    auto registers = platform::ReadRegisters(native);
    if(registers.Eip != native.Eip || registers.Esp != native.Esp ||
       !platform::BorrowFloatingPoint(native).fxSave.empty())
    {
        return false;
    }
    native.ContextFlags |= 0x20;
    auto floating = platform::BorrowFloatingPoint(native);
    registers.Eip += 4;
    registers.Eax = 0x5678;
    registers.SegCs = 0;
    if(!EmuPushContextFloat32(floating, 0x3f800000))
    {
        return false;
    }
    platform::WriteRegisters(native, registers, floating);
    return native.Eip == 0x10004 && native.Eax == 0x5678 && native.SegCs == 0x23 &&
           native.Dr0 == 0xfeed && native.ContextFlags == 0x10023 &&
           native.FloatSave.StatusWord == 0x3800 && native.ExtendedRegisters[4] == 0x80;
}
#endif
} // namespace

int main()
{
#ifdef _WIN32
    if(!TestNativeContext())
    {
        return 1;
    }
#endif
    return TestRegisters() && TestOperands() && TestFlags() && TestFloatingPoint() && TestDispatch() ? 0 : 2;
}
