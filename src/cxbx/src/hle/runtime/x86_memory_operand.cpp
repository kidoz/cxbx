#include "x86_memory_operand.h"
#include <bit>
#include <cstring>

std::uint32_t EmuContextRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex)
{
    switch(RegisterIndex & 0x07u)
    {
        case 0: return ContextRecord->Eax;
        case 1: return ContextRecord->Ecx;
        case 2: return ContextRecord->Edx;
        case 3: return ContextRecord->Ebx;
        case 4: return ContextRecord->Esp;
        case 5: return ContextRecord->Ebp;
        case 6: return ContextRecord->Esi;
        case 7: return ContextRecord->Edi;
    }

    return 0;
}

void EmuSetContextRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint32_t Value)
{
    switch(RegisterIndex & 0x07u)
    {
        case 0: ContextRecord->Eax = Value; break;
        case 1: ContextRecord->Ecx = Value; break;
        case 2: ContextRecord->Edx = Value; break;
        case 3: ContextRecord->Ebx = Value; break;
        case 4: ContextRecord->Esp = Value; break;
        case 5: ContextRecord->Ebp = Value; break;
        case 6: ContextRecord->Esi = Value; break;
        case 7: ContextRecord->Edi = Value; break;
    }
}

std::uint16_t EmuContextWordRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex)
{
    return (std::uint16_t)EmuContextRegister(ContextRecord, RegisterIndex);
}

void EmuSetContextWordRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint16_t Value)
{
    std::uint32_t OldValue = EmuContextRegister(ContextRecord, RegisterIndex);
    EmuSetContextRegister(ContextRecord, RegisterIndex, (OldValue & 0xFFFF0000) | Value);
}

std::uint8_t EmuContextByteRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex)
{
    switch(RegisterIndex & 0x07u)
    {
        case 0: return (std::uint8_t)ContextRecord->Eax;
        case 1: return (std::uint8_t)ContextRecord->Ecx;
        case 2: return (std::uint8_t)ContextRecord->Edx;
        case 3: return (std::uint8_t)ContextRecord->Ebx;
        case 4: return (std::uint8_t)(ContextRecord->Eax >> 8u);
        case 5: return (std::uint8_t)(ContextRecord->Ecx >> 8u);
        case 6: return (std::uint8_t)(ContextRecord->Edx >> 8u);
        case 7: return (std::uint8_t)(ContextRecord->Ebx >> 8u);
    }

    return 0;
}

void EmuSetContextByteRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint8_t Value)
{
    switch(RegisterIndex & 0x07u)
    {
        case 0: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFFFF00) | Value; break;
        case 1: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFFFF00) | Value; break;
        case 2: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFFFF00) | Value; break;
        case 3: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFFFF00) | Value; break;
        case 4: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFF00FF) | ((std::uint32_t)Value << 8u); break;
        case 5: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFF00FF) | ((std::uint32_t)Value << 8u); break;
        case 6: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFF00FF) | ((std::uint32_t)Value << 8u); break;
        case 7: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFF00FF) | ((std::uint32_t)Value << 8u); break;
    }
}

static bool EmuHasEvenParity(std::uint8_t Value)
{
    return std::popcount(Value) % 2 == 0;
}

void EmuSetTestFlags(cxbx::X86ThreadContext* ContextRecord, std::uint32_t Result, std::uint32_t SignFlagMask)
{
    static const std::uint32_t CarryFlag = 0x00000001;
    static const std::uint32_t ParityFlag = 0x00000004;
    static const std::uint32_t AdjustFlag = 0x00000010;
    static const std::uint32_t ZeroFlag = 0x00000040;
    static const std::uint32_t SignFlag = 0x00000080;
    static const std::uint32_t OverflowFlag = 0x00000800;

    std::uint32_t EFlags = ContextRecord->EFlags;
    EFlags &= ~(CarryFlag | ParityFlag | AdjustFlag | ZeroFlag | SignFlag | OverflowFlag);

    if(Result == 0)
    {
        EFlags |= ZeroFlag;
    }

    if((Result & SignFlagMask) != 0)
    {
        EFlags |= SignFlag;
    }

    if(EmuHasEvenParity((std::uint8_t)Result))
    {
        EFlags |= ParityFlag;
    }

    ContextRecord->EFlags = EFlags;
}

void EmuSetSubtractFlags(cxbx::X86ThreadContext* ContextRecord, std::uint32_t Left, std::uint32_t Right, std::uint32_t Result, std::uint32_t SignFlagMask)
{
    static const std::uint32_t CarryFlag = 0x00000001;
    static const std::uint32_t ParityFlag = 0x00000004;
    static const std::uint32_t AdjustFlag = 0x00000010;
    static const std::uint32_t ZeroFlag = 0x00000040;
    static const std::uint32_t SignFlag = 0x00000080;
    static const std::uint32_t OverflowFlag = 0x00000800;
    std::uint32_t Mask = SignFlagMask | (SignFlagMask - 1);
    Left &= Mask;
    Right &= Mask;
    Result &= Mask;

    std::uint32_t EFlags = ContextRecord->EFlags;
    EFlags &= ~(CarryFlag | ParityFlag | AdjustFlag | ZeroFlag | SignFlag | OverflowFlag);

    if(Left < Right)
    {
        EFlags |= CarryFlag;
    }

    if(Result == 0)
    {
        EFlags |= ZeroFlag;
    }

    if((Result & SignFlagMask) != 0)
    {
        EFlags |= SignFlag;
    }

    if(EmuHasEvenParity((std::uint8_t)Result))
    {
        EFlags |= ParityFlag;
    }

    if(((Left ^ Right ^ Result) & 0x10u) != 0)
    {
        EFlags |= AdjustFlag;
    }

    if(((Left ^ Right) & (Left ^ Result) & SignFlagMask) != 0)
    {
        EFlags |= OverflowFlag;
    }

    ContextRecord->EFlags = EFlags;
}

bool EmuDecodeModRmAddress(const cxbx::X86ThreadContext* ContextRecord, const std::uint8_t* Instruction, std::uint32_t* Address, std::uint32_t* Length)
{
    const unsigned ModRm = Instruction[1];
    std::uint32_t Mod = (ModRm >> 6u) & 0x03u;
    std::uint32_t Rm = ModRm & 0x07u;
    std::uint32_t Offset = 2;
    std::uint32_t Result = 0;

    if(Mod == 3)
    {
        return false;
    }

    if(Rm == 4)
    {
        const unsigned Sib = Instruction[Offset++];
        std::uint32_t Scale = 1u << ((Sib >> 6u) & 0x03u);
        std::uint32_t Index = (Sib >> 3u) & 0x07u;
        std::uint32_t Base = Sib & 0x07u;

        if(Mod == 0 && Base == 5)
        {
            std::memcpy(&Result, Instruction + Offset, sizeof(Result));
            Offset += 4;
        }
        else
        {
            Result = EmuContextRegister(ContextRecord, Base);
        }

        if(Index != 4)
        {
            Result += EmuContextRegister(ContextRecord, Index) * Scale;
        }
    }
    else if(Mod == 0 && Rm == 5)
    {
        std::memcpy(&Result, Instruction + Offset, sizeof(Result));
        Offset += 4;
    }
    else
    {
        Result = EmuContextRegister(ContextRecord, Rm);
    }

    if(Mod == 1)
    {
        Result += static_cast<std::int8_t>(Instruction[Offset++]);
    }
    else if(Mod == 2)
    {
        std::uint32_t displacement = 0;
        std::memcpy(&displacement, Instruction + Offset, sizeof(displacement));
        Result += displacement;
        Offset += 4;
    }

    *Address = Result;
    *Length = Offset;
    return true;
}

void EmuApplyMemoryFlags(cxbx::X86ThreadContext* context, std::uint8_t opcode, std::uint32_t memory, std::uint32_t reg)
{
    if(opcode == 0x85)
    {
        EmuSetTestFlags(context, memory & reg, 0x80000000);
        return;
    }
    const std::uint32_t left = opcode == 0x39 ? memory : reg;
    const std::uint32_t right = opcode == 0x39 ? reg : memory;
    EmuSetSubtractFlags(context, left, right, left - right, 0x80000000);
}

bool EmuReadContextXmmRegister(const cxbx::X86FloatingPoint& floating, std::uint32_t RegisterIndex, std::uint8_t Value[16])
{
    constexpr std::size_t XmmBase = 160;
    constexpr std::size_t RegisterSize = 16;
    if(!Value || RegisterIndex >= 8 || floating.fxSave.size() < XmmBase + (RegisterIndex + 1) * RegisterSize)
    {
        return false;
    }
    std::memcpy(Value, floating.fxSave.data() + XmmBase + RegisterIndex * RegisterSize, RegisterSize);
    return true;
}

static void EmuFloat32ToExtended(std::uint32_t Value, std::uint8_t Extended[10], std::uint16_t* Tag)
{
    const std::uint64_t Sign = (std::uint64_t)(Value >> 31u) << 15u;
    const std::uint32_t Exponent = (Value >> 23u) & 0xFFu;
    const std::uint32_t Fraction = Value & 0x7FFFFFu;
    std::uint64_t Significand = 0;
    std::uint16_t ExtendedExponent = 0;

    if(Exponent == 0)
    {
        if(Fraction == 0)
        {
            *Tag = 1; // zero
        }
        else
        {
            std::uint32_t HighestBit = 22;
            while((Fraction & (1UL << HighestBit)) == 0)
            {
                HighestBit--;
            }

            ExtendedExponent = (std::uint16_t)(16383 - 149 + HighestBit);
            Significand = (std::uint64_t)Fraction << (63 - HighestBit);
            *Tag = 0; // valid
        }
    }
    else if(Exponent == 0xFF)
    {
        ExtendedExponent = 0x7FFF;
        Significand = 0x8000000000000000ULL | ((std::uint64_t)Fraction << 40u);
        if(Fraction != 0)
        {
            Significand |= 0x4000000000000000ULL;
        }
        *Tag = 2; // special
    }
    else
    {
        ExtendedExponent = (std::uint16_t)(Exponent - 127 + 16383);
        Significand = 0x8000000000000000ULL | ((std::uint64_t)Fraction << 40u);
        *Tag = 0; // valid
    }

    std::memcpy(Extended, &Significand, sizeof(Significand));
    const std::uint16_t SignAndExponent = (std::uint16_t)(Sign | ExtendedExponent);
    std::memcpy(Extended + sizeof(Significand), &SignAndExponent, sizeof(SignAndExponent));
}

bool EmuPushContextFloat32(cxbx::X86FloatingPoint& floating, std::uint32_t Value)
{
    std::uint8_t Extended[10];
    std::uint16_t Tag = 0;
    EmuFloat32ToExtended(Value, Extended, &Tag);

    const unsigned status = static_cast<std::uint16_t>(floating.status);
    const unsigned Top = ((status >> 11u) - 1u) & 7u;
    const auto StatusWord = static_cast<std::uint16_t>((status & ~(7u << 11u)) | (Top << 11u));
    floating.status = StatusWord;

    const unsigned tags = static_cast<std::uint16_t>(floating.tag);
    const unsigned shift = Top * 2u;
    floating.tag = static_cast<std::uint16_t>((tags & ~(3u << shift)) | (static_cast<unsigned>(Tag) << shift));
    std::memmove(floating.registers.data() + 10,
                 floating.registers.data(), 70);
    std::memcpy(floating.registers.data(), Extended, sizeof(Extended));

    if(floating.fxSave.size() >= 32 + 8 * 16)
    {
        auto* FxSave = floating.fxSave.data();
        std::memcpy(FxSave + 2, &StatusWord, sizeof(StatusWord));
        FxSave[4] |= (std::uint8_t)(1u << Top);
        std::memmove(FxSave + 48, FxSave + 32, 7 * 16);
        std::memset(FxSave + 32, 0, 16);
        std::memcpy(FxSave + 32, Extended, sizeof(Extended));
    }

    return true;
}

bool IsRegisterMemoryTestOrCompare(std::uint8_t opcode)
{
    return opcode == 0x85 || opcode == 0x39 || opcode == 0x3B;
}
