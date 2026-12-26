#define POINTER_64 __ptr64
#include "vertical_blank.h"

#define DIRECTDRAW_VERSION 0x0700
#include <ddraw.h>
#include <wrl/client.h>
#include <mutex>

namespace cxbx::d3d8
{
namespace
{
using Microsoft::WRL::ComPtr;
std::mutex displayMutex;
ComPtr<IDirectDraw7> display;
} // namespace

HRESULT ConfigureVerticalBlank(bool enabled)
{
    ComPtr<IDirectDraw7> next;
    if(enabled)
    {
        HRESULT result = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(next.GetAddressOf()), IID_IDirectDraw7, nullptr);
        if(FAILED(result))
            return result;
        result = next->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        if(FAILED(result))
            return result;
    }
    const std::lock_guard lock(displayMutex);
    display.Swap(next);
    return S_OK;
}

HRESULT WaitForHostVerticalBlank()
{
    ComPtr<IDirectDraw7> current;
    {
        const std::lock_guard lock(displayMutex);
        current = display;
    }
    return current ? current->WaitForVerticalBlank(DDWAITVB_BLOCKBEGIN, nullptr) : S_FALSE;
}
} // namespace cxbx::d3d8
