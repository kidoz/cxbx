#define POINTER_64 __ptr64
#include "x86_memory_operand.h"
#include <cstring>

ULONG EmuContextRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    switch(RegisterIndex & 0x07)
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

void EmuSetContextRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, ULONG Value)
{
    switch(RegisterIndex & 0x07)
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

WORD EmuContextWordRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    return (WORD)EmuContextRegister(ContextRecord, RegisterIndex);
}

void EmuSetContextWordRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, WORD Value)
{
    ULONG OldValue = EmuContextRegister(ContextRecord, RegisterIndex);
    EmuSetContextRegister(ContextRecord, RegisterIndex, (OldValue & 0xFFFF0000) | Value);
}

BYTE EmuContextByteRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: return (BYTE)ContextRecord->Eax;
        case 1: return (BYTE)ContextRecord->Ecx;
        case 2: return (BYTE)ContextRecord->Edx;
        case 3: return (BYTE)ContextRecord->Ebx;
        case 4: return (BYTE)(ContextRecord->Eax >> 8);
        case 5: return (BYTE)(ContextRecord->Ecx >> 8);
        case 6: return (BYTE)(ContextRecord->Edx >> 8);
        case 7: return (BYTE)(ContextRecord->Ebx >> 8);
    }

    return 0;
}

void EmuSetContextByteRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, BYTE Value)
{
    switch(RegisterIndex & 0x07)
    {
        case 0: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFFFF00) | Value; break;
        case 1: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFFFF00) | Value; break;
        case 2: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFFFF00) | Value; break;
        case 3: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFFFF00) | Value; break;
        case 4: ContextRecord->Eax = (ContextRecord->Eax & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 5: ContextRecord->Ecx = (ContextRecord->Ecx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 6: ContextRecord->Edx = (ContextRecord->Edx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
        case 7: ContextRecord->Ebx = (ContextRecord->Ebx & 0xFFFF00FF) | ((ULONG)Value << 8); break;
    }
}

static bool EmuHasEvenParity(BYTE Value)
{
    bool Even = true;

    while(Value != 0)
    {
        Even = !Even;
        Value &= Value - 1;
    }

    return Even;
}

void EmuSetTestFlags(CONTEXT* ContextRecord, ULONG Result, ULONG SignFlagMask)
{
    static const ULONG CarryFlag = 0x00000001;
    static const ULONG ParityFlag = 0x00000004;
    static const ULONG AdjustFlag = 0x00000010;
    static const ULONG ZeroFlag = 0x00000040;
    static const ULONG SignFlag = 0x00000080;
    static const ULONG OverflowFlag = 0x00000800;

    ULONG EFlags = ContextRecord->EFlags;
    EFlags &= ~(CarryFlag | ParityFlag | AdjustFlag | ZeroFlag | SignFlag | OverflowFlag);

    if(Result == 0)
    {
        EFlags |= ZeroFlag;
    }

    if((Result & SignFlagMask) != 0)
    {
        EFlags |= SignFlag;
    }

    if(EmuHasEvenParity((BYTE)Result))
    {
        EFlags |= ParityFlag;
    }

    ContextRecord->EFlags = EFlags;
}

void EmuSetSubtractFlags(CONTEXT* ContextRecord, ULONG Left, ULONG Right, ULONG Result, ULONG SignFlagMask)
{
    static const ULONG CarryFlag = 0x00000001;
    static const ULONG ParityFlag = 0x00000004;
    static const ULONG AdjustFlag = 0x00000010;
    static const ULONG ZeroFlag = 0x00000040;
    static const ULONG SignFlag = 0x00000080;
    static const ULONG OverflowFlag = 0x00000800;
    ULONG Mask = SignFlagMask | (SignFlagMask - 1);
    Left &= Mask;
    Right &= Mask;
    Result &= Mask;

    ULONG EFlags = ContextRecord->EFlags;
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

    if(EmuHasEvenParity((BYTE)Result))
    {
        EFlags |= ParityFlag;
    }

    if(((Left ^ Right ^ Result) & 0x10) != 0)
    {
        EFlags |= AdjustFlag;
    }

    if(((Left ^ Right) & (Left ^ Result) & SignFlagMask) != 0)
    {
        EFlags |= OverflowFlag;
    }

    ContextRecord->EFlags = EFlags;
}

bool EmuDecodeModRmAddress(const CONTEXT* ContextRecord, const BYTE* Instruction, ULONG* Address, ULONG* Length)
{
    BYTE ModRm = Instruction[1];
    ULONG Mod = (ModRm >> 6) & 0x03;
    ULONG Rm = ModRm & 0x07;
    ULONG Offset = 2;
    ULONG Result = 0;

    if(Mod == 3)
    {
        return false;
    }

    if(Rm == 4)
    {
        BYTE Sib = Instruction[Offset++];
        ULONG Scale = 1 << ((Sib >> 6) & 0x03);
        ULONG Index = (Sib >> 3) & 0x07;
        ULONG Base = Sib & 0x07;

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
        Result += (LONG)(CHAR)Instruction[Offset++];
    }
    else if(Mod == 2)
    {
        ULONG displacement = 0;
        std::memcpy(&displacement, Instruction + Offset, sizeof(displacement));
        Result += displacement;
        Offset += 4;
    }

    *Address = Result;
    *Length = Offset;
    return true;
}

void EmuApplyMemoryFlags(CONTEXT* context, BYTE opcode, ULONG memory, ULONG reg)
{
    if(opcode == 0x85)
    {
        EmuSetTestFlags(context, memory & reg, 0x80000000);
        return;
    }
    const ULONG left = opcode == 0x39 ? memory : reg;
    const ULONG right = opcode == 0x39 ? reg : memory;
    EmuSetSubtractFlags(context, left, right, left - right, 0x80000000);
}
