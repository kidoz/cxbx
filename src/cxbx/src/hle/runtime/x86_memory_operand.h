#pragma once

#include "core/x86_exception.h"

std::uint32_t EmuContextRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex);
void EmuSetContextRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint32_t Value);
std::uint16_t EmuContextWordRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex);
void EmuSetContextWordRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint16_t Value);
std::uint8_t EmuContextByteRegister(const cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex);
void EmuSetContextByteRegister(cxbx::X86ThreadContext* ContextRecord, std::uint32_t RegisterIndex, std::uint8_t Value);
void EmuSetTestFlags(cxbx::X86ThreadContext* ContextRecord, std::uint32_t Result, std::uint32_t SignFlagMask);
void EmuSetSubtractFlags(cxbx::X86ThreadContext* ContextRecord, std::uint32_t Left, std::uint32_t Right, std::uint32_t Result, std::uint32_t SignFlagMask);
bool EmuDecodeModRmAddress(const cxbx::X86ThreadContext* ContextRecord, const std::uint8_t* Instruction, std::uint32_t* Address, std::uint32_t* Length);

// Operands have already been fetched from the correct address space.
// 39 compares memory to the register, 3B reverses them, 85 tests their bits.
void EmuApplyMemoryFlags(cxbx::X86ThreadContext* context, std::uint8_t opcode, std::uint32_t memory, std::uint32_t reg);

bool EmuReadContextXmmRegister(const cxbx::X86FloatingPoint& floating, std::uint32_t RegisterIndex, std::uint8_t Value[16]);
bool EmuPushContextFloat32(cxbx::X86FloatingPoint& floating, std::uint32_t Value);
bool IsRegisterMemoryTestOrCompare(std::uint8_t opcode);
