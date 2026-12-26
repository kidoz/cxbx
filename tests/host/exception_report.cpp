// SPDX-License-Identifier: MIT
#include "exception_report.h"

#include <thread>

using cxbx::runtime::ExceptionReport;

static bool ReportOnce()
{
    const ExceptionReport report(10, 20);
    return !report.Suppressed() && report.Count() == 1;
}

int main()
{
    {
        const ExceptionReport outer(10, 20);
        if(outer.Suppressed())
            return 1;

        // A competing thread reporting the same exception is independent.
        bool reported = false;
        std::thread worker([&]
                           { reported = ReportOnce(); });
        worker.join();
        if(!reported)
            return 2;
        {
            const ExceptionReport nested(30, 40);
            if(!nested.Nested() || !nested.Suppressed())
                return 3;
        }
        const ExceptionReport stillNested(30, 40);
        if(!stillNested.Nested() || outer.Count() != 1)
            return 4;
    }

    for(unsigned i = 2; i <= 5; ++i)
    {
        const ExceptionReport repeat(10, 20);
        if(repeat.Nested() || repeat.Count() != i || repeat.Suppressed() != (i > 3))
            return 5;
    }
    {
        const ExceptionReport differentSite(10, 21);
        if(differentSite.Suppressed() || differentSite.Count() != 1)
            return 6;
    }
    {
        const ExceptionReport differentCode(11, 21);
        if(differentCode.Suppressed() || differentCode.Count() != 1)
            return 7;
    }
    // Returning early from a recovered report also ends the recursion guard.
    if(!ReportOnce())
        return 8;
    const ExceptionReport afterReturn(10, 20);
    return afterReturn.Suppressed() || afterReturn.Count() != 2 ? 9 : 0;
}
