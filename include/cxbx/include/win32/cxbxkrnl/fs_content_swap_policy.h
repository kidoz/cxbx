// Policy for selecting the safe LDT-less FS content-swap mode.
#pragma once

#include <cstddef>
#include <cstdint>

// movzx eax, byte ptr fs:[24h] followed by an XAPI or DSOUND IRQL test.
constexpr bool EmuIsInlineIrqlRead(const std::uint8_t* code, std::size_t size, bool streamFlush = false)
{
    if(size < 9 || code[0] != 0x64 || code[1] != 0x0F || code[2] != 0xB6 ||
       code[3] != 0x05 || code[4] != 0x24 || code[5] || code[6] || code[7])
        return false;
    // Stream flush saves IRQL before testing the voice flags. Only count
    // this site in profiles verified with the extra DSOUND read.
    if(streamFlush && size >= 23 && code[8] == 0x33 && code[9] == 0xDB && code[10] == 0x88 &&
       code[11] == 0x45 && code[12] == 0xFF && code[13] == 0x8B && code[14] == 0x45 &&
       code[15] == 0xF8 && code[16] == 0x89 && code[17] == 0x5D && code[18] == 0xF4 &&
       code[19] == 0xF6 && code[20] == 0x40 && code[21] == 0x12 && code[22] == 1)
        return true;
    // Later DSOUND stream flush and XACT passive-level callback checks.
    if(streamFlush && size >= 17 && code[8] == 0x33 && code[9] == 0xFF &&
       code[10] == 0xF6 && code[11] == 0x46 && code[12] == 0x12 && code[13] == 1 &&
       code[14] == 0x88 && code[15] == 0x45 && code[16] == 0xFF)
        return true;
    if(streamFlush && size >= 15 && code[8] == 0x33 && code[9] == 0xC9 &&
       code[10] == 0x84 && code[11] == 0xC0 && code[12] == 0x0F && code[13] == 0x94 && code[14] == 0xC1)
        return true;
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
