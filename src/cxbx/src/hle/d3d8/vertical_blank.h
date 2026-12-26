#pragma once

#include <windows.h>

namespace cxbx::d3d8
{
// Only the host VSync option needs a DirectDraw device. A disabled wait
// returns S_FALSE immediately. Reconfiguration lets pending waits finish.
HRESULT ConfigureVerticalBlank(bool enabled);
HRESULT WaitForHostVerticalBlank();
} // namespace cxbx::d3d8
