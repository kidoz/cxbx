// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->xapi_emulation.cpp
// *
// *  This file is part of the cxbx project.
// *
// *  cxbx and cxbe are free software; you can redistribute them
// *  and/or modify them under the terms of the GNU General Public
// *  License as published by the Free Software Foundation; either
// *  version 2 of the license, or (at your option) any later version.
// *
// *  This program is distributed in the hope that it will be useful,
// *  but WITHOUT ANY WARRANTY; without even the implied warranty of
// *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// *  GNU General Public License for more details.
// *
// *  You should have recieved a copy of the GNU General Public License
// *  along with this program; see the file LICENSE.
// *  If not, write to the Free Software Foundation, Inc.,
// *  59 Temple Place - Suite 330, Bostom, MA 02111-1307, USA.
// *
// *  (c) 2002-2003 Aaron Robinson <caustik@caustik.com>
// *
// *  All rights reserved
// *
// ******************************************************************
#define _XBOXKRNL_LOCAL_

#undef FIELD_OFFSET // prevent macro redefinition warnings
#define POINTER_64 __ptr64

#include <windows.h>
#include "core/trace.h"
#include "core/environment.h"
#include "core/profile_clock.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <mutex>

#include "emulation_runtime.h"
#include "../runtime/runtime_options.h"
#include "win32/native_thread.h"
#include "win32/native_sync.h"
#include "win32/native_call.h"
#include "win32/native_memory.h"
#include "win32/native_status.h"
#include "core/heap_ownership.h"
#include "fs_emulation.h"
#include "core/host_input.h"
#include "../input/input_swap_clock.h"
#include "../kernel/file_handles.h"
#include "../kernel/object_handles.h"

using cxbx::platform::NativeHeap;

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "xapi_emulation.h"
#include "dinput_emulation.h"
}; // namespace XTL

static bool EmuHeapTraceEnabled()
{
    static const bool Enabled = []
    {
        char Value[2] = {};
        return cxbx::platform::ReadEnvironment("CXBX_HEAP_TRACE", Value) != 0;
    }();
    return Enabled;
}

static cxbx::HeapOwnership g_HeapOwnership;

static bool EmuXInputInjectionConfigured()
{
    char buffer[2] = {};
    return cxbx::platform::ReadEnvironment("CXBX_INPUT_STATE", buffer) != 0 ||
           cxbx::platform::ReadEnvironment("CXBX_INPUT_POLL_SEQUENCE", buffer) != 0 ||
           cxbx::platform::ReadEnvironment("CXBX_INPUT_SWAP_SEQUENCE", buffer) != 0 ||
           cxbx::platform::ReadEnvironment("CXBX_INPUT_STATE_SEQUENCE", buffer) != 0;
}

struct EmuInputConnectionSnapshot
{
    DWORD currentMask;
    DWORD changedMask;
    DWORD generations[4];
};

struct EmuInjectedConnectionState
{
    bool initialized;
    bool firstRefreshPending;
    DWORD masks[32];
    DWORD intermediateMasks[32];
    bool pairedMasks[32];
    DWORD maskCount;
    DWORD nextMask;
    EmuInputConnectionSnapshot snapshot;
};

static EmuInjectedConnectionState g_EmuInjectedConnections = {};

static void EmuXInputObserveInjectedMask(DWORD currentMask)
{
    currentMask &= 0x0Fu;
    const DWORD transitionMask =
        g_EmuInjectedConnections.snapshot.currentMask ^ currentMask;
    g_EmuInjectedConnections.snapshot.currentMask = currentMask;
    g_EmuInjectedConnections.snapshot.changedMask |= transitionMask;
    for(DWORD port = 0; port < 4; ++port)
    {
        if((transitionMask & (1u << port)) != 0)
        {
            ++g_EmuInjectedConnections.snapshot.generations[port];
            if(g_EmuInjectedConnections.snapshot.generations[port] == 0)
            {
                ++g_EmuInjectedConnections.snapshot.generations[port];
            }
        }
    }
}

static void EmuXInputInitializeInjectedConnections()
{
    if(g_EmuInjectedConnections.initialized)
    {
        return;
    }

    char buffer[256] = {};
    const DWORD length = cxbx::platform::ReadEnvironment("CXBX_INPUT_MASK_SEQUENCE", buffer);
    if(length != 0 && length < sizeof(buffer))
    {
        char* cursor = buffer;
        while(g_EmuInjectedConnections.maskCount < 32)
        {
            char* end = nullptr;
            const DWORD mask = static_cast<DWORD>(strtoul(cursor, &end, 0));
            if(end == cursor)
            {
                break;
            }

            DWORD finalMask = mask;
            bool paired = false;
            if(*end == '>')
            {
                char* second = end + 1;
                finalMask = static_cast<DWORD>(strtoul(second, &end, 0));
                if(end == second)
                {
                    break;
                }
                paired = true;
            }

            const DWORD index = g_EmuInjectedConnections.maskCount++;
            g_EmuInjectedConnections.masks[index] = finalMask & 0x0Fu;
            g_EmuInjectedConnections.intermediateMasks[index] = mask & 0x0Fu;
            g_EmuInjectedConnections.pairedMasks[index] = paired;
            if(*end != ',')
            {
                break;
            }
            cursor = end + 1;
        }
    }

    if(g_EmuInjectedConnections.maskCount == 0)
    {
        g_EmuInjectedConnections.masks[0] = 1u;
        g_EmuInjectedConnections.maskCount = 1;
    }

    EmuXInputObserveInjectedMask(g_EmuInjectedConnections.masks[0]);
    g_EmuInjectedConnections.nextMask = 1;
    g_EmuInjectedConnections.firstRefreshPending = true;
    g_EmuInjectedConnections.initialized = true;
}

static EmuInputConnectionSnapshot EmuXInputInjectedConnectionSnapshot(
    bool advance, bool consumeChanges)
{
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    EmuXInputInitializeInjectedConnections();
    if(advance)
    {
        if(g_EmuInjectedConnections.firstRefreshPending)
        {
            g_EmuInjectedConnections.firstRefreshPending = false;
        }
        else if(g_EmuInjectedConnections.nextMask <
                g_EmuInjectedConnections.maskCount)
        {
            const DWORD index = g_EmuInjectedConnections.nextMask++;
            if(g_EmuInjectedConnections.pairedMasks[index])
            {
                EmuXInputObserveInjectedMask(
                    g_EmuInjectedConnections.intermediateMasks[index]);
            }
            EmuXInputObserveInjectedMask(g_EmuInjectedConnections.masks[index]);
        }
    }

    EmuInputConnectionSnapshot snapshot = g_EmuInjectedConnections.snapshot;
    if(consumeChanges)
    {
        g_EmuInjectedConnections.snapshot.changedMask = 0;
    }
    return snapshot;
}

static EmuInputConnectionSnapshot EmuXInputConnectionSnapshot(
    bool advanceInjectedMask, bool consumeChanges, bool refreshHost = true)
{
    if(EmuXInputInjectionConfigured())
    {
        return EmuXInputInjectedConnectionSnapshot(advanceInjectedMask,
                                                   consumeChanges);
    }

    EmuInputConnectionSnapshot snapshot = {};
    unsigned long fault{};
    if(!cxbx::platform::TryNativeCall([&]
                                      { XTL::EmuDInputGetConnectionSnapshot(refreshHost, consumeChanges ? TRUE : FALSE,
                                                                            &snapshot.currentMask,
                                                                            &snapshot.changedMask,
                                                                            snapshot.generations); }, &fault))
    {
        static std::atomic_flag warned{};
        if(!warned.test_and_set())
        {
            printf("EmuXapi (0x%X): *WARNING* host input query faulted (0x%08lX); reporting no devices.\n",
                   cxbx::trace::HostThreadId(), fault);
            fflush(stdout);
        }
    }
    return snapshot;
}

XTL::PXPP_DEVICE_TYPE XTL::EmuGamepadDeviceType = nullptr;
// Some XAPI builds initialize USB natively. Start the insertion sequence
// on the first device query even when EmuXInitDevices never ran.
static std::atomic<bool>& GamepadEnumerationPending()
{
    static std::atomic<bool> pending{ cxbx::runtime::Current().profile.deferGamepadEnumeration };
    return pending;
}

static bool EmuIsGamepadType(XTL::PXPP_DEVICE_TYPE type)
{
    return !XTL::EmuGamepadDeviceType || XTL::EmuGamepadDeviceType == type;
}

static void EmuXInputRefreshDeviceType(
    XTL::PXPP_DEVICE_TYPE deviceType,
    const EmuInputConnectionSnapshot& snapshot)
{
    const DWORD observedChanges =
        (deviceType->CurrentConnected ^ snapshot.currentMask) |
        snapshot.changedMask;
    deviceType->CurrentConnected = snapshot.currentMask;
    deviceType->ChangeConnected |= observedChanges;
}

// Separate opens of one port can have different polling policies. The guest
// receives an opaque number, never a pointer to the host record.
struct EmuInputDevice
{
    DWORD port;
    DWORD generation;
    bool manual;
    std::mutex mutex;
    XTL::XINPUT_STATE sample{};
};

static std::mutex g_InputHandlesMutex;
static std::map<HANDLE, std::shared_ptr<EmuInputDevice>> g_InputHandles;

static HANDLE EmuXInputMakeHandle(DWORD port, DWORD generation, bool manual)
try
{
    auto device = std::make_shared<EmuInputDevice>();
    device->port = port;
    device->generation = generation;
    device->manual = manual;
    const std::lock_guard lock(g_InputHandlesMutex);
    static DWORD next = 0;
    HANDLE handle;
    do
    {
        handle = reinterpret_cast<HANDLE>(++next);
    } while(!handle || handle == INVALID_HANDLE_VALUE || g_InputHandles.contains(handle));
    g_InputHandles.emplace(handle, std::move(device));
    return handle;
}
catch(const std::bad_alloc&)
{
    return nullptr;
}

enum class EmuInputHandleStatus
{
    Invalid,
    Disconnected,
    Connected,
};

static EmuInputHandleStatus EmuXInputValidateHandle(HANDLE handle, DWORD* port,
                                                    std::shared_ptr<EmuInputDevice>* result = nullptr,
                                                    bool refreshHost = true)
{
    std::shared_ptr<EmuInputDevice> device;
    {
        const std::lock_guard lock(g_InputHandlesMutex);
        const auto it = g_InputHandles.find(handle);
        if(it == g_InputHandles.end())
        {
            return EmuInputHandleStatus::Invalid;
        }
        device = it->second;
    }
    *port = device->port;
    // State reads and polls sample the host only through EmuXInputReadSample.
    // Refreshing here would poll every port, even on a manual cached read.
    const auto snapshot = EmuXInputConnectionSnapshot(false, false, refreshHost);
    if((snapshot.currentMask & (1u << *port)) == 0 || snapshot.generations[*port] != device->generation)
    {
        return EmuInputHandleStatus::Disconnected;
    }
    if(result)
    {
        *result = std::move(device);
    }
    return EmuInputHandleStatus::Connected;
}

// ******************************************************************
// * func: EmuRtlCreateHeap
// ******************************************************************
PVOID WINAPI XTL::EmuRtlCreateHeap(
    IN ULONG Flags,
    IN PVOID Base OPTIONAL,
    IN ULONG Reserve OPTIONAL,
    IN ULONG Commit,
    IN BOOLEAN Lock OPTIONAL,
    IN PVOID RtlHeapParams OPTIONAL)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuRtlCreateHeap\n"
               "(\n"
               "   Flags               : 0x%.8lX\n"
               "   Base                : 0x%p\n"
               "   Reserve             : 0x%.8lX\n"
               "   Commit              : 0x%.8lX\n"
               "   Lock                : 0x%.08X\n"
               "   RtlHeapParams       : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), Flags, Base, Reserve, Commit, Lock, RtlHeapParams);
    }
#endif

    PVOID pRet = NativeHeap::Create(Flags, Base, Reserve, Commit, Lock);

    if(EmuHeapTraceEnabled())
    {
        printf("HEAP| create flags=0x%.08lX reserve=0x%.08lX commit=0x%.08lX heap=0x%.08lX\n",
               Flags, Reserve, Commit, reinterpret_cast<ULONG>(pRet));
    }

    EmuSwapFS(); // XBox FS

    return pRet;
}

// ******************************************************************
// * func: EmuRtlAllocateHeap
// ******************************************************************
PVOID WINAPI XTL::EmuRtlAllocateHeap(
    IN HANDLE hHeap,
    IN DWORD dwFlags,
    IN SIZE_T dwBytes)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuRtlAllocateHeap\n"
               "(\n"
               "   hHeap               : 0x%p\n"
               "   dwFlags             : 0x%.8lX\n"
               "   dwBytes             : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), hHeap, dwFlags, dwBytes);
    }
#endif

    PVOID pRet = NativeHeap{ hHeap }.Allocate(dwFlags, dwBytes);
    g_HeapOwnership.Track(hHeap, pRet);

    if(EmuHeapTraceEnabled())
    {
        printf("HEAP| alloc heap=0x%.08lX flags=0x%.08lX size=0x%.08lX ptr=0x%.08lX\n",
               reinterpret_cast<ULONG>(hHeap), dwFlags,
               static_cast<ULONG>(dwBytes), reinterpret_cast<ULONG>(pRet));
    }

    EmuSwapFS(); // XBox FS

    return pRet;
}

// ******************************************************************
// * func: EmuRtlReAllocateHeap
// ******************************************************************
PVOID WINAPI XTL::EmuRtlReAllocateHeap(
    IN HANDLE hHeap,
    IN DWORD dwFlags,
    IN PVOID lpMem,
    IN SIZE_T dwBytes)
{
    EmuSwapFS(); // Win2k/XP FS

    const bool Tracked = g_HeapOwnership.Take(hHeap, lpMem);
    PVOID pRet = NativeHeap{ hHeap }.Resize(dwFlags, lpMem, dwBytes);
    if(pRet != NULL)
    {
        g_HeapOwnership.Track(hHeap, pRet);
    }
    else if(Tracked)
    {
        g_HeapOwnership.Track(hHeap, lpMem);
    }

    if(EmuHeapTraceEnabled())
    {
        printf("HEAP| realloc heap=0x%.08lX flags=0x%.08lX old=0x%.08lX size=0x%.08lX ptr=0x%.08lX\n",
               reinterpret_cast<ULONG>(hHeap), dwFlags,
               reinterpret_cast<ULONG>(lpMem), static_cast<ULONG>(dwBytes),
               reinterpret_cast<ULONG>(pRet));
    }

    EmuSwapFS(); // XBox FS

    return pRet;
}

// ******************************************************************
// * func: EmuRtlFreeHeap
// ******************************************************************
BOOL WINAPI XTL::EmuRtlFreeHeap(
    IN HANDLE hHeap,
    IN DWORD dwFlags,
    IN PVOID lpMem)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuRtlFreeHeap\n"
               "(\n"
               "   hHeap               : 0x%p\n"
               "   dwFlags             : 0x%.8lX\n"
               "   lpMem               : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hHeap, dwFlags, lpMem);
    }
#endif

    const bool Tracked = g_HeapOwnership.Take(hHeap, lpMem);
    const bool ProcessOwned = !Tracked && NativeHeap::Process().Owns(lpMem);
    const bool Valid = Tracked || ProcessOwned || lpMem == NULL ||
                       NativeHeap{ hHeap }.Owns(lpMem);
    if(EmuHeapTraceEnabled())
    {
        printf("HEAP| free heap=0x%.08lX flags=0x%.08lX ptr=0x%.08lX valid=%u tracked=%u process=%u\n",
               reinterpret_cast<ULONG>(hHeap), dwFlags,
               reinterpret_cast<ULONG>(lpMem), Valid ? 1u : 0u,
               Tracked ? 1u : 0u, ProcessOwned ? 1u : 0u);
        fflush(stdout);
    }

    BOOL bRet = FALSE;
    if(ProcessOwned)
    {
        bRet = NativeHeap::Process().Free(dwFlags, lpMem);
    }
    else if(Valid)
    {
        bRet = NativeHeap{ hHeap }.Free(dwFlags, lpMem);
        if(!bRet && Tracked)
        {
            g_HeapOwnership.Track(hHeap, lpMem);
        }
    }

    EmuSwapFS(); // XBox FS

    return bRet;
}

// ******************************************************************
// * func: EmuRtlSizeHeap
// ******************************************************************
SIZE_T WINAPI XTL::EmuRtlSizeHeap(
    IN HANDLE hHeap,
    IN DWORD dwFlags,
    IN PVOID lpMem)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuRtlSizeHeap\n"
               "(\n"
               "   hHeap               : 0x%p\n"
               "   dwFlags             : 0x%.8lX\n"
               "   lpMem               : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hHeap, dwFlags, lpMem);
    }
#endif

    SIZE_T ret = NativeHeap{ hHeap }.Size(dwFlags, lpMem);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: XapiUnknownBad1
// ******************************************************************
// NOTE: This does some hard disk verification and other things
VOID WINAPI XTL::EmuXapiUnknownBad1(
    IN DWORD dwUnknown)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXapiUnknownBad1\n"
               "(\n"
               "   dwUnknown           : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), dwUnknown);
    }
#endif

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuQueryPerformanceCounter
// ******************************************************************
BOOL WINAPI XTL::EmuQueryPerformanceCounter(
    PLARGE_INTEGER lpPerformanceCount)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuQueryPerformanceCounter\n"
               "(\n"
               "   lpPerformanceCount  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), lpPerformanceCount);
    }
#endif

    static const auto origin = cxbx::ProfileNow();
    lpPerformanceCount->QuadPart = cxbx::XapiCounter(cxbx::ProfileNow() - origin);

    EmuSwapFS(); // XBox FS

    return TRUE;
}

// ******************************************************************
// * func: EmuQueryPerformanceFrequency
// ******************************************************************
BOOL WINAPI XTL::EmuQueryPerformanceFrequency(
    PLARGE_INTEGER lpFrequency)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuQueryPerformanceFrequency\n"
               "(\n"
               "   lpFrequency         : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), lpFrequency);
    }
#endif

    lpFrequency->QuadPart = cxbx::XapiFrequency;

    EmuSwapFS(); // XBox FS

    return TRUE;
}

// ******************************************************************
// * func: EmuXMountUtilityDrive
// ******************************************************************
BOOL WINAPI XTL::EmuXMountUtilityDrive(
    BOOL fFormatClean)
{
// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        EmuSwapFS(); // Win2k/XP FS
        printf("EmuXapi (0x%X): EmuXMountUtilityDrive\n"
               "(\n"
               "   fFormatClean        : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), fFormatClean);
        EmuSwapFS(); // XBox FS
    }
#endif

    EmuSwapFS();
    const BOOL mounted = EmuMountUtilityDrive(fFormatClean != FALSE);
    if(!mounted)
    {
        SetLastError(ERROR_ACCESS_DENIED);
    }
    EmuSwapFS();
    return mounted;
}

BOOL WINAPI XTL::EmuXMountSecondaryUtilityDrive()
{
    EmuSwapFS();
    const BOOL mounted = EmuMountSecondaryUtilityDrive();
    if(!mounted)
    {
        SetLastError(ERROR_NOT_READY);
    }
    EmuSwapFS();
    return mounted;
}

BOOL WINAPI XTL::EmuXSwapUtilityDrives()
{
    EmuSwapFS();
    const BOOL swapped = EmuSwapUtilityDrives();
    if(!swapped)
    {
        SetLastError(ERROR_NOT_READY);
    }
    EmuSwapFS();
    return swapped;
}

// ******************************************************************
// * func: EmuXInitDevices
// ******************************************************************
VOID WINAPI XTL::EmuXInitDevices(
    DWORD Unknown1,
    PVOID Unknown2)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInitDevices\n"
               "(\n"
               "   Unknown1            : 0x%.8lX\n"
               "   Unknown2            : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), Unknown1, Unknown2);
    }
#endif

    // Heroes initializes its player slots on the insertion event after
    // XInitDevices. Keep the first device query empty while USB starts.
    const bool defer = cxbx::runtime::Current().profile.deferGamepadEnumeration;
    GamepadEnumerationPending() = defer;
    if(EmuGamepadDeviceType != nullptr)
    {
        const auto snapshot = defer ? EmuInputConnectionSnapshot{} : EmuXInputConnectionSnapshot(false, true);
        EmuGamepadDeviceType->CurrentConnected = snapshot.currentMask;
        EmuGamepadDeviceType->PreviousConnected = snapshot.currentMask;
        EmuGamepadDeviceType->ChangeConnected = 0;
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuXGetDevices
// ******************************************************************
DWORD WINAPI XTL::EmuXGetDevices(
    PXPP_DEVICE_TYPE DeviceType)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXGetDevices\n"
               "(\n"
               "   DeviceType          : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), DeviceType);
    }
#endif

    DWORD ret = 0;

    if(DeviceType != nullptr && EmuIsGamepadType(DeviceType))
    {
        const auto snapshot = GamepadEnumerationPending().exchange(false)
                                  ? EmuInputConnectionSnapshot{}
                                  : EmuXInputConnectionSnapshot(true, true);
        EmuXInputRefreshDeviceType(DeviceType, snapshot);
        ret = DeviceType->CurrentConnected;
        DeviceType->ChangeConnected = 0;
        DeviceType->PreviousConnected = DeviceType->CurrentConnected;
    }
    else if(!DeviceType)
    {
        EmuCleanup("Unknown DeviceType");
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuXGetDeviceChanges
// ******************************************************************
BOOL WINAPI XTL::EmuXGetDeviceChanges(
    PXPP_DEVICE_TYPE DeviceType,
    PDWORD pdwInsertions,
    PDWORD pdwRemovals)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXGetDeviceChanges\n"
               "(\n"
               "   DeviceType          : 0x%p\n"
               "   pdwInsertions       : 0x%p\n"
               "   pdwRemovals         : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), DeviceType, pdwInsertions, pdwRemovals);
    }
#endif

    BOOL changed = FALSE;
    if(DeviceType && pdwInsertions && pdwRemovals && !EmuIsGamepadType(DeviceType))
    {
        *pdwInsertions = 0;
        *pdwRemovals = 0;
    }
    else if(DeviceType != nullptr && pdwInsertions != nullptr && pdwRemovals != nullptr)
    {
        const EmuInputConnectionSnapshot snapshot =
            EmuXInputConnectionSnapshot(true, true);
        EmuXInputRefreshDeviceType(DeviceType, snapshot);
        GamepadEnumerationPending() = false;
        if(DeviceType->ChangeConnected == 0)
        {
            *pdwInsertions = 0;
            *pdwRemovals = 0;
        }
        else
        {
            *pdwInsertions = DeviceType->CurrentConnected &
                             ~DeviceType->PreviousConnected;
            *pdwRemovals = DeviceType->PreviousConnected &
                           ~DeviceType->CurrentConnected;

            const DWORD removeInsert = DeviceType->ChangeConnected &
                                       DeviceType->CurrentConnected &
                                       DeviceType->PreviousConnected;
            *pdwInsertions |= removeInsert;
            *pdwRemovals |= removeInsert;
            changed = (*pdwInsertions | *pdwRemovals) != 0 ? TRUE : FALSE;

            DeviceType->ChangeConnected = 0;
            DeviceType->PreviousConnected = DeviceType->CurrentConnected;
        }
    }

    EmuSwapFS(); // XBox FS

    return changed;
}

// ******************************************************************
// * func: EmuXInputOpen
// ******************************************************************
HANDLE WINAPI XTL::EmuXInputOpen(
    IN PXPP_DEVICE_TYPE DeviceType,
    IN DWORD dwPort,
    IN DWORD dwSlot,
    IN PXINPUT_POLLING_PARAMETERS pPollingParameters OPTIONAL)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputOpen\n"
               "(\n"
               "   DeviceType          : 0x%p\n"
               "   dwPort              : 0x%.8lX\n"
               "   dwSlot              : 0x%.8lX\n"
               "   pPollingParameters  : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), DeviceType, dwPort, dwSlot, pPollingParameters);
    }
#endif

    HANDLE ret = nullptr;

    if(DeviceType != nullptr && dwPort < 4 && EmuIsGamepadType(DeviceType))
    {
        const EmuInputConnectionSnapshot snapshot =
            EmuXInputConnectionSnapshot(false, false);
        if((snapshot.currentMask & (1u << dwPort)) != 0)
        {
            ret = EmuXInputMakeHandle(dwPort, snapshot.generations[dwPort],
                                      pPollingParameters && !pPollingParameters->fAutoPoll);
        }
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuXInputClose
// ******************************************************************
VOID WINAPI XTL::EmuXInputClose(
    IN HANDLE hDevice)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputClose\n"
               "(\n"
               "   hDevice             : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hDevice);
    }
#endif

    {
        const std::lock_guard lock(g_InputHandlesMutex);
        g_InputHandles.erase(hDevice);
    }

    EmuSwapFS(); // XBox FS

    return;
}

// ******************************************************************
// * func: EmuXInputGetCapabilities
// ******************************************************************
DWORD WINAPI XTL::EmuXInputGetCapabilities(
    IN HANDLE hDevice,
    OUT PXINPUT_CAPABILITIES pCapabilities)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputGetCapabilities\n"
               "(\n"
               "   hDevice             : 0x%p\n"
               "   pCapabilities       : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hDevice, pCapabilities);
    }
#endif

    DWORD ret = ERROR_INVALID_HANDLE;
    DWORD port = 0;

    if(pCapabilities == nullptr)
    {
        ret = ERROR_INVALID_PARAMETER;
    }
    else
    {
        const EmuInputHandleStatus status =
            EmuXInputValidateHandle(hDevice, &port);
        if(status == EmuInputHandleStatus::Disconnected)
        {
            ret = ERROR_DEVICE_NOT_CONNECTED;
        }
        else if(status == EmuInputHandleStatus::Connected)
        {
            ZeroMemory(pCapabilities, sizeof(*pCapabilities));
            pCapabilities->SubType = XINPUT_DEVSUBTYPE_GC_GAMEPAD;
            pCapabilities->In.Gamepad.wButtons = 0x00FFu;
            memset(pCapabilities->In.Gamepad.bAnalogButtons, 0xFF,
                   sizeof(pCapabilities->In.Gamepad.bAnalogButtons));
            pCapabilities->In.Gamepad.sThumbLX = 32767;
            pCapabilities->In.Gamepad.sThumbLY = 32767;
            pCapabilities->In.Gamepad.sThumbRX = 32767;
            pCapabilities->In.Gamepad.sThumbRY = 32767;
            pCapabilities->Out.Rumble.wLeftMotorSpeed = 0xFFFFu;
            pCapabilities->Out.Rumble.wRightMotorSpeed = 0xFFFFu;
            ret = ERROR_SUCCESS;
        }
    }

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * EmuXInputInjectState
// ******************************************************************
// Headless input injection returns a synthetic pad state instead of polling
// the host controller. Static format:
//   CXBX_INPUT_STATE="0x<wButtons>[,A,B,X,Y,Black,White,LT,RT]"
// Timed format (milliseconds relative to the first XInputGetState call):
//   CXBX_INPUT_STATE_SEQUENCE="0@0x0;8000@0x10;8200@0x0"
// CXBX_INPUT_POLL_SEQUENCE uses connected port-zero reads starting at zero.
// CXBX_INPUT_RELEASE_AFTER_POLL=1 returns to the host after the final poll.
// CXBX_INPUT_SWAP_SEQUENCE counts successful swapchain presentations since the first read.
static bool EmuXInputInjectState(XTL::PXINPUT_STATE pState)
{
    static std::mutex injectionMutex;
    const std::lock_guard lock(injectionMutex);
    static bool byPoll = false;
    static bool releaseAfterPoll = false;
    static bool bySwap = false;
    static DWORD previousSwap = 0;
    static DWORD poll = 0;
    enum class InjectionMode
    {
        Unchecked,
        Off,
        Static,
        Sequence,
    };
    static InjectionMode mode = InjectionMode::Unchecked;
    static HostInput::GamepadState staticState{};
    static HostInput::InjectedGamepadSequence sequence;
    static DWORD sequenceStartTick = 0;
    static DWORD packetNumber = 0;
    static std::size_t lastFrame = (std::numeric_limits<std::size_t>::max)();

    if(mode == InjectionMode::Unchecked)
    {
        char sequenceText[16384] = {};
        byPoll = cxbx::platform::HasEnvironment("CXBX_INPUT_POLL_SEQUENCE");
        char release[2]{};
        releaseAfterPoll = byPoll &&
                           cxbx::platform::ReadEnvironment("CXBX_INPUT_RELEASE_AFTER_POLL", release) == 1 &&
                           release[0] == '1';
        bySwap = !byPoll && cxbx::platform::HasEnvironment("CXBX_INPUT_SWAP_SEQUENCE");
        const char* variable = byPoll ? "CXBX_INPUT_POLL_SEQUENCE" : bySwap ? "CXBX_INPUT_SWAP_SEQUENCE"
                                                                            : "CXBX_INPUT_STATE_SEQUENCE";
        const DWORD sequenceLength = cxbx::platform::ReadEnvironment(variable, sequenceText);
        if(sequenceLength != 0 && sequenceLength < sizeof(sequenceText))
        {
            if(sequence.Parse(sequenceText))
            {
                mode = InjectionMode::Sequence;
                sequenceStartTick = cxbx::Milliseconds32();
                printf("EmuXapi: %s input injection active (%zu frames)\n",
                       byPoll ? "poll" : bySwap ? "swap"
                                                : "timed",
                       sequence.Size());
            }
            else
            {
                mode = InjectionMode::Off;
                printf("EmuXapi: invalid %s, input injection disabled\n", variable);
            }
        }
        else
        {
            char stateText[256] = {};
            const DWORD stateLength = cxbx::platform::ReadEnvironment("CXBX_INPUT_STATE", stateText);
            if(stateLength != 0 && stateLength < sizeof(stateText) &&
               HostInput::ParseInjectedGamepadState(stateText, staticState))
            {
                mode = InjectionMode::Static;
                printf("EmuXapi: input injection active (wButtons=0x%04X)\n",
                       staticState.buttons);
            }
            else
            {
                mode = InjectionMode::Off;
            }
        }
        fflush(stdout);
    }

    if(mode == InjectionMode::Off)
    {
        return false;
    }

    HostInput::GamepadState injectedState = staticState;
    std::size_t frame = 0;
    if(mode == InjectionMode::Sequence)
    {
        const DWORD position = byPoll ? poll : bySwap ? HostInput::inputSwapClock.Position()
                                                      : cxbx::Milliseconds32() - sequenceStartTick;
        frame = sequence.FrameIndexAt(position);
        injectedState = sequence.StateAt(position);
        if(frame != lastFrame)
        {
            if(bySwap)
            {
                if(poll == 0)
                    printf("EmuXapi: swap input origin=%u\n", HostInput::inputSwapClock.Origin());
                printf("EmuXapi: swap input frame=%zu swap=%lu poll=%lu buttons=0x%04X previous=%lu\n",
                       frame, position, poll, injectedState.buttons, previousSwap);
            }
            else
            {
                printf("EmuXapi: %s input frame=%zu %s=%lu buttons=0x%04X\n",
                       byPoll ? "poll" : "timed", frame, byPoll ? "poll" : "elapsed",
                       position, injectedState.buttons);
            }
            fflush(stdout);
        }
        if(bySwap)
            previousSwap = position;
        if((byPoll || bySwap) && poll < MAXDWORD)
        {
            ++poll;
        }
        // Deliver the final state exactly once, including a final button-up.
        // On the next call XInputGetState resumes the normal input path.
        if(releaseAfterPoll && frame == sequence.Size() - 1)
        {
            mode = InjectionMode::Off;
            printf("EmuXapi: poll input released after poll=%lu\n", position);
            fflush(stdout);
        }
    }
    if(frame != lastFrame)
    {
        ++packetNumber;
        lastFrame = frame;
    }

    ZeroMemory(pState, sizeof(*pState));
    pState->dwPacketNumber = packetNumber;
    pState->Gamepad.wButtons = injectedState.buttons;
    memcpy(pState->Gamepad.bAnalogButtons, injectedState.analogButtons.data(),
           injectedState.analogButtons.size());
    pState->Gamepad.sThumbLX = injectedState.leftThumbX;
    pState->Gamepad.sThumbLY = injectedState.leftThumbY;
    pState->Gamepad.sThumbRX = injectedState.rightThumbX;
    pState->Gamepad.sThumbRY = injectedState.rightThumbY;

    return true;
}

// Keep transitions only, indexed by successful reads on the replay port.
static void RecordPortZeroState(const XTL::XINPUT_STATE& state)
{
    static const bool enabled = cxbx::platform::HasEnvironment("CXBX_RECORD_PAD");
    if(!enabled)
    {
        return;
    }
    static std::mutex mutex;
    const std::lock_guard lock(mutex);
    static DWORD poll = 0;
    static unsigned int changes = 0;
    static XTL::XINPUT_GAMEPAD previous{};
    const auto& pad = state.Gamepad;
    if(changes > HostInput::MaxInjectedGamepadFrames)
    {
        return;
    }
    const DWORD index = poll++;
    if(index != 0 && std::memcmp(&previous, &pad, sizeof(pad)) == 0)
    {
        return;
    }
    if(++changes > HostInput::MaxInjectedGamepadFrames)
    {
        printf("EmuXapi: recording overflow\n");
    }
    else
    {
        previous = pad;
        const auto& a = pad.bAnalogButtons;
        printf("EmuXapi: recorded poll=%lu state=%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
               index, pad.wButtons, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7],
               pad.sThumbLX, pad.sThumbLY, pad.sThumbRX, pad.sThumbRY);
    }
    fflush(stdout);
}

// ******************************************************************
// * func: EmuXInputReadSample
// ******************************************************************
static DWORD EmuXInputReadSample(DWORD port, XTL::XINPUT_STATE* state)
{
    if(port == 0 && EmuXInputInjectState(state))
    {
        return ERROR_SUCCESS;
    }
    const bool connected = cxbx::platform::NativeCallOr(false, [&]
                                                        { return XTL::EmuDInputPoll(port, state); });
    return connected ? ERROR_SUCCESS : ERROR_DEVICE_NOT_CONNECTED;
}

static DWORD EmuXInputRead(HANDLE handle, XTL::XINPUT_STATE* output)
{
    DWORD port{};
    std::shared_ptr<EmuInputDevice> device;
    const auto status = EmuXInputValidateHandle(handle, &port, &device, false);
    if(status != EmuInputHandleStatus::Connected)
    {
        return status == EmuInputHandleStatus::Disconnected ? ERROR_DEVICE_NOT_CONNECTED : ERROR_INVALID_HANDLE;
    }
    // A null output is an explicit XInputPoll. Auto-poll devices ignore it.
    if(!output && !device->manual)
    {
        return ERROR_SUCCESS;
    }
    if(device->manual)
    {
        const std::lock_guard lock(device->mutex);
        if(!output)
        {
            return EmuXInputReadSample(port, &device->sample);
        }
        *output = device->sample;
    }
    else
    {
        const auto error = EmuXInputReadSample(port, output);
        if(error != ERROR_SUCCESS)
        {
            return error;
        }
    }
    if(port == 0)
    {
        RecordPortZeroState(*output);
    }
    return ERROR_SUCCESS;
}

DWORD WINAPI XTL::EmuXInputGetState(
    IN HANDLE hDevice,
    OUT PXINPUT_STATE pState)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputGetState\n"
               "(\n"
               "   hDevice             : 0x%p\n"
               "   pState              : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hDevice, pState);
    }
#endif

    const DWORD ret = pState ? EmuXInputRead(hDevice, pState) : ERROR_INVALID_PARAMETER;

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuXInputPoll
// ******************************************************************
DWORD WINAPI XTL::EmuXInputPoll(
    IN HANDLE hDevice)
{
    EmuSwapFS(); // Win2k/XP FS

#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputPoll\n"
               "(\n"
               "   hDevice             : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hDevice);
    }
#endif

    const DWORD ret = EmuXInputRead(hDevice, nullptr);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * XInput feedback completion
// ******************************************************************
struct EmuFeedbackRequest
{
    HANDLE device;
    XTL::PXINPUT_FEEDBACK_HEADER header;
    std::shared_ptr<void> event;
    WORD left;
    WORD right;
};

static DWORD WINAPI EmuCompleteFeedback(void* context)
{
    const std::unique_ptr<EmuFeedbackRequest> request(static_cast<EmuFeedbackRequest*>(context));
    DWORD port{};
    DWORD result = ERROR_DEVICE_NOT_CONNECTED;
    if(EmuXInputValidateHandle(request->device, &port) == EmuInputHandleStatus::Connected)
    {
        result = port == 0 && EmuXInputInjectionConfigured()
                     ? ERROR_SUCCESS
                     : XTL::EmuDInputSetState(port, request->left, request->right);
    }
    // The title can reuse the feedback storage as soon as status changes.
    // Pin the guest event independently and publish status before signaling.
    cxbx::platform::TryNativeCall([&]
                                  {
        // The guest header is byte packed. Avoid binding an atomic_ref to
        // a potentially unaligned DWORD. x86 issues a single status store.
        std::atomic_thread_fence(std::memory_order_release);
        request->header->dwStatus = result; });
    if(request->event)
    {
        cxbx::platform::NativeSync{ request->event.get() }.Set();
    }
    return 0;
}

static DWORD EmuSubmitFeedback(HANDLE handle, XTL::PXINPUT_FEEDBACK feedback)
{
    if(!feedback)
    {
        return ERROR_INVALID_PARAMETER;
    }
    auto& header = feedback->Header;
    DWORD port{};
    const auto status = EmuXInputValidateHandle(handle, &port);
    if(status != EmuInputHandleStatus::Connected)
    {
        return header.dwStatus = status == EmuInputHandleStatus::Disconnected
                                     ? ERROR_DEVICE_NOT_CONNECTED
                                     : ERROR_INVALID_HANDLE;
    }
    auto event = EmuPinSyncHandle(header.hEvent);
    if(header.hEvent && !event)
    {
        return header.dwStatus = ERROR_INVALID_HANDLE;
    }
    auto* request = new(std::nothrow) EmuFeedbackRequest{
        handle, &header, std::move(event), feedback->Rumble.wLeftMotorSpeed, feedback->Rumble.wRightMotorSpeed
    };
    header.dwStatus = ERROR_IO_PENDING;
    if(!request || !cxbx::platform::NativeThread::QueueWork(EmuCompleteFeedback, request))
    {
        delete request;
        return header.dwStatus = ERROR_NOT_ENOUGH_MEMORY;
    }
    return ERROR_IO_PENDING;
}

DWORD WINAPI XTL::EmuXInputSetState(
    IN HANDLE hDevice,
    IN OUT PXINPUT_FEEDBACK pFeedback)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXInputSetState\n"
               "(\n"
               "   hDevice             : 0x%p\n"
               "   pFeedback           : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hDevice, pFeedback);
    }
#endif

    const DWORD ret = EmuSubmitFeedback(hDevice, pFeedback);

    EmuSwapFS(); // XBox FS

    return ret;
}

// ******************************************************************
// * func: EmuCreateMutex
// ******************************************************************
HANDLE WINAPI XTL::EmuCreateMutex(
    LPSECURITY_ATTRIBUTES lpMutexAttributes,
    BOOL bInitialOwner,
    LPCSTR lpName)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuCreateMutex\n"
               "(\n"
               "   lpMutexAttributes   : 0x%p\n"
               "   bInitialOwner       : 0x%.08X\n"
               "   lpName              : 0x%p (%s)\n"
               ");\n",
               cxbx::trace::HostThreadId(), lpMutexAttributes, bInitialOwner, lpName, lpName);
    }
#endif

    // Guest mutexes stay in the guest namespace and have no host security descriptor.
    (void)lpMutexAttributes;
    HANDLE hRet{};
    const auto status = EmuCreateSyncHandle(&hRet, cxbx::kernel::SyncKind::Mutant, lpName ? lpName : "", 0x80, bInitialOwner, 0);
    if(status == static_cast<NTSTATUS>(cxbx::kernel::ObjectNameExists))
    {
        SetLastError(ERROR_ALREADY_EXISTS);
    }
    else if(status != 0)
    {
        SetLastError(status == static_cast<NTSTATUS>(cxbx::kernel::WrongObjectType) ? ERROR_INVALID_HANDLE : ERROR_NOT_ENOUGH_MEMORY);
    }
    else
    {
        SetLastError(ERROR_SUCCESS);
    }

    EmuSwapFS(); // XBox FS

    return hRet;
}

// ******************************************************************
// * func: EmuCloseHandle
// ******************************************************************
BOOL WINAPI XTL::EmuCloseHandle(
    HANDLE hObject)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuCloseHandle\n"
               "(\n"
               "   hObject             : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hObject);
    }
#endif

    const NTSTATUS status = EmuCloseHostHandle(hObject);
    const BOOL bRet = status == 0;
    if(!bRet)
        SetLastError(cxbx::platform::NativeDosError(status));

    EmuSwapFS(); // XBox FS

    return bRet;
}

// ******************************************************************
// * func: EmuSetThreadPriority
// ******************************************************************
BOOL WINAPI XTL::EmuSetThreadPriority(
    HANDLE hThread,
    int nPriority)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuSetThreadPriority\n"
               "(\n"
               "   hThread             : 0x%p\n"
               "   nPriority           : 0x%.08X\n"
               ");\n",
               cxbx::trace::HostThreadId(), hThread, nPriority);
    }
#endif

    BOOL bRet = cxbx::platform::NativeThread{ hThread }.SetPriority(nPriority);

    EmuSwapFS(); // XBox FS

    return bRet;
}

// ******************************************************************
// * func: EmuGetExitCodeThread
// ******************************************************************
BOOL WINAPI XTL::EmuGetExitCodeThread(
    HANDLE hThread,
    LPDWORD lpExitCode)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuGetExitCodeThread\n"
               "(\n"
               "   hThread             : 0x%p\n"
               "   lpExitCode          : 0x%p\n"
               ");\n",
               cxbx::trace::HostThreadId(), hThread, lpExitCode);
    }
#endif

    BOOL bRet = cxbx::platform::NativeThread{ hThread }.ExitCode(lpExitCode);

    EmuSwapFS(); // XBox FS

    return bRet;
}

// ******************************************************************
// * func: EmuXapiInitProcess
// ******************************************************************
VOID WINAPI XTL::EmuXapiInitProcess()
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXapiInitProcess();\n", cxbx::trace::HostThreadId());
    }
#endif

    // ******************************************************************
    // * Call RtlCreateHeap
    // ******************************************************************
    {
        RTL_HEAP_PARAMETERS HeapParameters;

        ZeroMemory(&HeapParameters, sizeof(HeapParameters));

        HeapParameters.Length = sizeof(HeapParameters);

        EmuSwapFS(); // XBox FS

        uint32 dwPeHeapReserve = g_pXbeHeader->dwPeHeapReserve;
        uint32 dwPeHeapCommit = g_pXbeHeader->dwPeHeapCommit;

#define HEAP_GROWABLE 0x00000002

        *XTL::EmuXapiProcessHeap = XTL::g_pRtlCreateHeap(HEAP_GROWABLE, 0, dwPeHeapReserve, dwPeHeapCommit, 0, &HeapParameters);
    }

    return;
}

// ******************************************************************
// * data: EmuXapiProcessHeap
// ******************************************************************
PVOID* XTL::EmuXapiProcessHeap;

// ******************************************************************
// * func: g_pRtlCreateHeap
// ******************************************************************
XTL::pfRtlCreateHeap XTL::g_pRtlCreateHeap;

// ******************************************************************
// * func: EmuXapiThreadStartup
// ******************************************************************
VOID WINAPI XTL::EmuXapiThreadStartup(
    DWORD dwDummy1,
    DWORD dwDummy2)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXapiThreadStartup\n"
               "(\n"
               "   dwDummy1            : 0x%.8lX\n"
               "   dwDummy2            : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), dwDummy1, dwDummy2);
    }
#endif

    EmuSwapFS(); // XBox FS

    // TODO: Call thread notify routines ?

    // Some guest workers use a plain RET instead of RET 4. Restore the
    // wrapper's frame for either convention before returning to the proxy.
    __asm
    {
        mov eax, dwDummy1
        mov ecx, dwDummy2
        mov esi, esp
        push ecx
        call eax
        mov esp, esi
    }

    return;
}

/* Too High Level!
// ******************************************************************
// * func: XapiSetupPerTitleDriveLetters
// ******************************************************************
XTL::NTSTATUS CDECL XTL::XapiSetupPerTitleDriveLetters(DWORD dwTitleId, LPCWSTR wszTitleName)
{
    EmuSwapFS();   // Win2k/XP FS

    // ******************************************************************
    // * debug trace
    // ******************************************************************
    #ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): XapiSetupPerTitleDriveLetters\n"
               "(\n"
               "   dwTitleId           : 0x%.08X\n"
               "   wszTitleName        : 0x%.08X\n"
               ");\n",
                cxbx::trace::HostThreadId(), dwTitleId, wszTitleName);
    }
    #endif

    NTSTATUS ret = STATUS_SUCCESS;

    EmuSwapFS();   // XBox FS

    return ret;
}
*/
// ******************************************************************
// * func: EmuXapiBootDash
// ******************************************************************
VOID WINAPI XTL::EmuXapiBootDash(DWORD UnknownA, DWORD UnknownB, DWORD UnknownC)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): EmuXapiBootDash\n"
               "(\n"
               "   UnknownA            : 0x%.8lX\n"
               "   UnknownB            : 0x%.8lX\n"
               "   UnknownC            : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), UnknownA, UnknownB, UnknownC);
    }
#endif

    EmuCleanup(nullptr);
}

// ******************************************************************
// * func: EmuXCalculateSignatureBegin
// ******************************************************************
HANDLE WINAPI XTL::EmuXCalculateSignatureBegin(DWORD dwFlags)
{
    EmuSwapFS(); // Win2k/XP FS

// ******************************************************************
// * debug trace
// ******************************************************************
#ifdef _DEBUG_TRACE
    {
        printf("EmuXapi (0x%X): XCalculateSignatureBegin\n"
               "(\n"
               "   dwFlags             : 0x%.8lX\n"
               ");\n",
               cxbx::trace::HostThreadId(), dwFlags);
    }
#endif

    EmuSwapFS(); // XBox FS

    // return a fake handle value for now
    return (PVOID)0xAAAAAAAA;
}
