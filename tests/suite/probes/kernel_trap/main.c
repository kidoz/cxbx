// SPDX-License-Identifier: MIT
//
// The original missing-export probe now calls implemented kernel routines.
// Keep its suite name for existing runners and check the returned values.
#include "xtrace.h"
#include <xboxkrnl/xboxkrnl.h>

int main(void)
{
    xt_begin("v1", "kernel_trap");
    const ULONGLONG frequency = KeQueryPerformanceFrequency();
    const ULONGLONG start = KeQueryPerformanceCounter();
    KeStallExecutionProcessor(1000);
    const ULONGLONG end = KeQueryPerformanceCounter();
    xt_ev("counter frequency=%llu start=%llu end=%llu", frequency, start, end);
    xt_check_bool("ke.performance_frequency", 1, frequency == 3375000);
    xt_check_bool("ke.performance_advanced", 1, end > start);
    return xt_end();
}
