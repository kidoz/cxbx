// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbx->xbox_controller.h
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
#ifndef XBCONTROLLER_H
#define XBCONTROLLER_H

#include "cxbx.h"
#include "core/error.h"
#include "core/device_settings.h"
#include "mutex.h"

#include <cstdio>
#include <cstring>

// ******************************************************************
// * prevent name collisions
// ******************************************************************
namespace XTL
{
#include "xapi_emulation.h"
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include "dinput_emulation.h"
}; // namespace XTL

class XBController : public Error, private XBControllerSettings
{
    friend class EmuShared;
  public:
    // ******************************************************************
    // * Initialization
    // ******************************************************************
    XBController();
    ~XBController();

    // ******************************************************************
    // * Import existing registry settings
    // ******************************************************************
    void Load(const char* szRegistryKey);

    // ******************************************************************
    // * Configuration
    // ******************************************************************
    void ConfigBegin(HWND hwnd, XBCtrlObject object);
    bool ConfigPoll(char* szStatus); // true if polling detected a change
    void ConfigEnd();

    // ******************************************************************
    // * Listening
    // ******************************************************************
    void ListenBegin(HWND hwnd);
    bool ListenPoll(XTL::XINPUT_STATE* Controller);
    void ListenEnd();
    bool HasInputDevice() const;

    // ******************************************************************
    // * DirectInput Init / Cleanup
    // ******************************************************************
    void DInputInit(HWND hwnd);
    void DInputCleanup();

    // ******************************************************************
    // * Check if a device is currently in the configuration
    // ******************************************************************
    bool DeviceIsUsed(const char* szDeviceName);

    // ******************************************************************
    // * Input Device Name Lookup Table
    // ******************************************************************
    static const char* m_DeviceNameLookup[XBCTRL_OBJECT_COUNT];

  private:
    // ******************************************************************
    // * Object Mapping
    // ******************************************************************
    void Map(XBCtrlObject object, const char* szDeviceName, DWORD dwInfo, DWORD dwFlags);

    // ******************************************************************
    // * Find the look-up value for a DeviceName (creating if needed)
    // ******************************************************************
    int Insert(const char* szDeviceName);

    // ******************************************************************
    // * Update the object lookup offsets for a device
    // ******************************************************************
    void ReorderObjects(const char* szDeviceName, int pos);

    // ******************************************************************
    // * Controller and Objects Enumeration
    // ******************************************************************
    BOOL EnumGameCtrlCallback(XTL::LPCDIDEVICEINSTANCE lpddi);
    BOOL EnumObjectsCallback(XTL::LPCDIDEVICEOBJECTINSTANCE lpddoi);

    // ******************************************************************
    // * Wrapper Function for Enumeration
    // ******************************************************************
    friend BOOL CALLBACK WrapEnumGameCtrlCallback(XTL::LPCDIDEVICEINSTANCE lpddi, LPVOID pvRef);
    friend BOOL CALLBACK WrapEnumObjectsCallback(XTL::LPCDIDEVICEOBJECTINSTANCE lpddoi, LPVOID pvRef);

    // ******************************************************************
    // * DirectInput
    // ******************************************************************
    XTL::LPDIRECTINPUT8 m_pDirectInput8;

    // ******************************************************************
    // * DirectInput Devices
    // ******************************************************************
    struct InputDevice
    {
        XTL::LPDIRECTINPUTDEVICE8 m_Device;
        unsigned m_Flags;
    } m_InputDevice[XBCTRL_MAX_DEVICES]{};

    // ******************************************************************
    // * DirectInput Enumeration Types
    // ******************************************************************
    enum XBCtrlState
    {
        XBCTRL_STATE_NONE = 0,
        XBCTRL_STATE_CONFIG,
        XBCTRL_STATE_LISTEN
    };
    // ******************************************************************
    // * Current State
    // ******************************************************************
    enum XBCtrlState m_CurrentState;

    // ******************************************************************
    // * Config State Variables
    // ******************************************************************
    LONG lPrevMouseX{}, lPrevMouseY{}, lPrevMouseZ{};
    XBCtrlObject CurConfigObject{};

    // ******************************************************************
    // * Etc State Variables
    // ******************************************************************
    int m_dwInputDeviceCount;
    int m_dwCurObject{};
};

// ******************************************************************
// * Detection Sensitivity
// ******************************************************************
#define DETECT_SENSITIVITY_JOYSTICK 25000
#define DETECT_SENSITIVITY_BUTTON   0
#define DETECT_SENSITIVITY_MOUSE    5
#define DETECT_SENSITIVITY_POV      50000

#endif
