// SPDX-License-Identifier: MIT
// Keep the comparison at one guest EIP and vary the observed RAMIN value.
#include "xtest.h"
#include <stdint.h>

int main(void)
{
    xt_begin("v1", "mmio_poll");
    volatile uint32_t* word = (volatile uint32_t*)0xFD710000u;
    uint32_t matches = 0;
    for(uint32_t phase = 0; phase < 3; phase++)
    {
        *word = phase & 1;
        for(uint32_t i = 0; i < 8192; i++)
        {
            unsigned char equal;
            __asm__ volatile("cmpl $0, %1\n\tsete %0" : "=q"(equal) : "m"(*word) : "cc");
            matches += equal;
        }
    }
    xt_check_u32("poll.changed", 16384, matches);
    xt_check_u32("poll.final", 0, *word);
    return xt_end();
}
