// SPDX-License-Identifier: MIT
#include "vertical_blank.h"

int main()
{
    using namespace cxbx::d3d8;
    if(ConfigureVerticalBlank(false) != S_OK || WaitForHostVerticalBlank() != S_FALSE)
        return 1;

    // Enabling waits requires a display. The default host suite covers
    // the path used by headless runs and titles with VSync disabled.
    if(!GetEnvironmentVariableA("CXBX_TEST_VBLANK", nullptr, 0))
        return 0;
    for(int i = 0; i < 3; ++i)
    {
        if(ConfigureVerticalBlank(true) != S_OK || WaitForHostVerticalBlank() != S_OK)
            return 2;
        if(ConfigureVerticalBlank(false) != S_OK || WaitForHostVerticalBlank() != S_FALSE)
            return 3;
    }
    return 0;
}
