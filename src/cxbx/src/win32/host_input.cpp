// Windows XInput and raw input notifications.
#include "platform/gamepad_backend.h"

#define POINTER_64 __ptr64
#include <windows.h>

namespace
{
struct NativeXInputState
{
    DWORD packetNumber;
    HostInput::XInputGamepad gamepad;
};

struct NativeXInputVibration
{
    WORD leftMotorSpeed;
    WORD rightMotorSpeed;
};

static_assert(sizeof(HostInput::XInputGamepad) == 12,
              "The host XInput gamepad ABI must remain 12 bytes.");
static_assert(sizeof(NativeXInputState) == 16,
              "The host XInput state ABI must remain 16 bytes.");
static_assert(sizeof(NativeXInputVibration) == 4,
              "The host XInput vibration ABI must remain 4 bytes.");

using XInputGetStateFunction = DWORD(WINAPI*)(DWORD, NativeXInputState*);
using XInputSetStateFunction = DWORD(WINAPI*)(DWORD, NativeXInputVibration*);

HMODULE g_xinputModule = nullptr;
XInputGetStateFunction g_xinputGetState = nullptr;
XInputSetStateFunction g_xinputSetState = nullptr;
HWND g_notificationWindow = nullptr;

std::array<RAWINPUTDEVICE, 3> MakeRawInputDevices(HWND window, DWORD flags)
{
    return { RAWINPUTDEVICE{ 0x01, 0x04, flags, window },
             RAWINPUTDEVICE{ 0x01, 0x05, flags, window },
             RAWINPUTDEVICE{ 0x01, 0x08, flags, window } };
}

void DetachWindowUnlocked()
{
    if(g_notificationWindow == nullptr)
    {
        return;
    }

    auto devices = MakeRawInputDevices(nullptr, RIDEV_REMOVE);
    RegisterRawInputDevices(devices.data(), static_cast<UINT>(devices.size()),
                            sizeof(RAWINPUTDEVICE));
    g_notificationWindow = nullptr;
}

} // namespace

namespace HostInput::backend
{
bool Initialize()
{
    if(g_xinputGetState != nullptr && g_xinputSetState != nullptr)
    {
        return true;
    }

    constexpr std::array<const char*, 3> DllNames = {
        "xinput1_4.dll",
        "xinput1_3.dll",
        "xinput9_1_0.dll",
    };

    for(const char* dllName : DllNames)
    {
        HMODULE module = LoadLibraryExA(dllName, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if(module == nullptr)
        {
            continue;
        }

        auto getState = reinterpret_cast<XInputGetStateFunction>(
            GetProcAddress(module, "XInputGetState"));
        auto setState = reinterpret_cast<XInputSetStateFunction>(
            GetProcAddress(module, "XInputSetState"));
        if(getState != nullptr && setState != nullptr)
        {
            g_xinputModule = module;
            g_xinputGetState = getState;
            g_xinputSetState = setState;
            return true;
        }

        FreeLibrary(module);
    }

    return false;
}

void Discover(std::uint32_t)
{
} // XInput assigns ports itself.

bool AttachWindow(void* nativeWindow)
{
    HWND window = static_cast<HWND>(nativeWindow);
    if(g_notificationWindow == window)
    {
        return true;
    }

    DetachWindowUnlocked();
    auto devices = MakeRawInputDevices(window, RIDEV_DEVNOTIFY);
    if(!RegisterRawInputDevices(devices.data(), static_cast<UINT>(devices.size()),
                                sizeof(RAWINPUTDEVICE)))
    {
        return false;
    }

    g_notificationWindow = window;
    return true;
}

std::uint32_t Poll(std::uint32_t port, XInputGamepad& state)
{
    NativeXInputState native{};
    const auto result = g_xinputGetState(port, &native);
    state = native.gamepad;
    return result;
}

std::uint32_t Rumble(std::uint32_t port, std::uint16_t left, std::uint16_t right)
{
    NativeXInputVibration vibration{ left, right };
    return g_xinputSetState(port, &vibration);
}

void Shutdown()
{
    DetachWindowUnlocked();
    g_xinputGetState = nullptr;
    g_xinputSetState = nullptr;
    if(g_xinputModule)
    {
        FreeLibrary(g_xinputModule);
        g_xinputModule = nullptr;
    }
}
} // namespace HostInput::backend
