// Policy for selecting the safe LDT-less FS content-swap mode.
#pragma once

#include <cstddef>
#include <cstdint>

// movzx eax, byte ptr fs:[24h] followed by an XAPI or DSOUND IRQL test.
constexpr bool EmuIsInlineIrqlRead(const std::uint8_t* code, std::size_t size)
{
    if(size < 9 || code[0] != 0x64 || code[1] != 0x0F || code[2] != 0xB6 ||
       code[3] != 0x05 || code[4] != 0x24 || code[5] || code[6] || code[7])
        return false;
    // Older DSOUND builds also use a leaf getter, or load a local
    // between reading IRQL and comparing it to DISPATCH_LEVEL.
    if(code[8] == 0xC3)
        return true;
    if(size < 10)
        return false;
    return (size >= 15 && code[8] == 0x8B && code[9] == 0x55 && code[10] == 0xFC &&
            code[11] == 0xB1 && code[12] == 2 && code[13] == 0x3A && code[14] == 0xC1) ||
           (code[8] == 0x3C && code[9] == 2) ||
           (code[8] == 0x84 && code[9] == 0xC0) ||
           (size >= 12 && code[8] == 0xB1 && code[9] == 2 && code[10] == 0x3A && code[11] == 0xC1);
}

inline bool EmuFsContentSwapEnabledByOverride(const char* overrideValue)
{
    return overrideValue == nullptr ||
           overrideValue[0] != '0' ||
           overrideValue[1] != '\0';
}
