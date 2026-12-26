#pragma once

#include <windows.h>

ULONG EmuContextRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex);
void EmuSetContextRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, ULONG Value);
WORD EmuContextWordRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex);
void EmuSetContextWordRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, WORD Value);
BYTE EmuContextByteRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex);
void EmuSetContextByteRegister(CONTEXT* ContextRecord, ULONG RegisterIndex, BYTE Value);
void EmuSetTestFlags(CONTEXT* ContextRecord, ULONG Result, ULONG SignFlagMask);
void EmuSetSubtractFlags(CONTEXT* ContextRecord, ULONG Left, ULONG Right, ULONG Result, ULONG SignFlagMask);
bool EmuDecodeModRmAddress(const CONTEXT* ContextRecord, const BYTE* Instruction, ULONG* Address, ULONG* Length);

// Operands have already been fetched from the correct address space.
// 39 compares memory to the register, 3B reverses them, 85 tests their bits.
void EmuApplyMemoryFlags(CONTEXT* context, BYTE opcode, ULONG memory, ULONG reg);

bool EmuReadContextXmmRegister(const CONTEXT* ContextRecord, ULONG RegisterIndex, BYTE Value[16]);
bool EmuPushContextFloat32(CONTEXT* ContextRecord, ULONG Value);
bool IsRegisterMemoryTestOrCompare(BYTE opcode);
