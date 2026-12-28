// Host regression coverage for the LDT-less FS content-swap default.
#include "fs_content_swap_policy.h"

#include <array>
#include <cstdio>

namespace
{
constexpr std::uint8_t read[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x3C, 2 };
constexpr std::uint8_t test[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x84, 0xC0 };
constexpr std::uint8_t compare[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0xB1, 2, 0x3A, 0xC1 };
constexpr std::uint8_t other[] = { 0x64, 0x0F, 0xB6, 5, 0x28, 0, 0, 0, 0x3C, 2 };
constexpr std::uint8_t getter[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0xC3 };
constexpr std::uint8_t local[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x8B, 0x55, 0xFC, 0xB1, 2, 0x3A, 0xC1 };
constexpr std::uint8_t flush[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x33, 0xDB, 0x88, 0x45,
                                   0xFF, 0x8B, 0x45, 0xF8, 0x89, 0x5D, 0xF4, 0xF6, 0x40, 0x12, 1 };
constexpr std::uint8_t laterFlush[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x33, 0xFF,
                                        0xF6, 0x46, 0x12, 1, 0x88, 0x45, 0xFF };
constexpr std::uint8_t passive[] = { 0x64, 0x0F, 0xB6, 5, 0x24, 0, 0, 0, 0x33, 0xC9,
                                     0x84, 0xC0, 0x0F, 0x94, 0xC1 };
static_assert(EmuIsInlineIrqlRead(laterFlush, sizeof(laterFlush), true));
static_assert(!EmuIsInlineIrqlRead(laterFlush, sizeof(laterFlush) - 1, true));
static_assert(!EmuIsInlineIrqlRead(laterFlush, sizeof(laterFlush)));
static_assert(EmuIsInlineIrqlRead(passive, sizeof(passive), true));
static_assert(!EmuIsInlineIrqlRead(passive, sizeof(passive) - 1, true));
static_assert(!EmuIsInlineIrqlRead(passive, sizeof(passive)));
static_assert(EmuIsInlineIrqlRead(flush, sizeof(flush), true));
static_assert(!EmuIsInlineIrqlRead(flush, sizeof(flush) - 1, true));
static_assert(!EmuIsInlineIrqlRead(flush, sizeof(flush)));
static_assert(EmuIsInlineIrqlRead(getter, sizeof(getter)));
static_assert(!EmuIsInlineIrqlRead(getter, sizeof(getter) - 1));
static_assert(EmuIsInlineIrqlRead(local, sizeof(local)));
static_assert(!EmuIsInlineIrqlRead(local, sizeof(local) - 1));
static_assert(EmuIsInlineIrqlRead(read, sizeof(read)));
static_assert(EmuIsInlineIrqlRead(test, sizeof(test)));
static_assert(EmuIsInlineIrqlRead(compare, sizeof(compare)));
static_assert(!EmuIsInlineIrqlRead(compare, sizeof(compare) - 1));
static_assert(!EmuIsInlineIrqlRead(read, sizeof(read) - 1));
static_assert(!EmuIsInlineIrqlRead(other, sizeof(other)));

struct PolicyCase
{
    const char* overrideValue;
    bool expectedEnabled;
    const char* description;
};

} // namespace

int main()
{
    constexpr std::array cases = {
        PolicyCase{ nullptr, true, "unset defaults to safe content-swap" },
        PolicyCase{ "", true, "empty override keeps the safe default" },
        PolicyCase{ "0", false, "zero selects legacy mode" },
        PolicyCase{ "1", true, "one enables content-swap" },
        PolicyCase{ "00", true, "only an exact zero selects legacy mode" },
    };

    for(const PolicyCase& policyCase : cases)
    {
        const bool actualEnabled =
            EmuFsContentSwapEnabledByOverride(policyCase.overrideValue);
        if(actualEnabled != policyCase.expectedEnabled)
        {
            std::fprintf(stderr, "FS content-swap policy failed: %s\n",
                         policyCase.description);
            return 1;
        }
    }

    std::puts("FS content-swap policy: safe default and legacy opt-out verified");
    return 0;
}
