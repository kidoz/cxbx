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
#pragma once

#include <cstdint>

// ******************************************************************
// * Xbox Controller Object IDs
// ******************************************************************
enum XBCtrlObject
{
    // ******************************************************************
    // * Analog Axis
    // ******************************************************************
    XBCTRL_OBJECT_LTHUMBPOSX = 0,
    XBCTRL_OBJECT_LTHUMBNEGX,
    XBCTRL_OBJECT_LTHUMBPOSY,
    XBCTRL_OBJECT_LTHUMBNEGY,
    XBCTRL_OBJECT_RTHUMBPOSX,
    XBCTRL_OBJECT_RTHUMBNEGX,
    XBCTRL_OBJECT_RTHUMBPOSY,
    XBCTRL_OBJECT_RTHUMBNEGY,
    // ******************************************************************
    // * Analog Buttons
    // ******************************************************************
    XBCTRL_OBJECT_A,
    XBCTRL_OBJECT_B,
    XBCTRL_OBJECT_X,
    XBCTRL_OBJECT_Y,
    XBCTRL_OBJECT_BLACK,
    XBCTRL_OBJECT_WHITE,
    XBCTRL_OBJECT_LTRIGGER,
    XBCTRL_OBJECT_RTRIGGER,
    // ******************************************************************
    // * Digital Buttons
    // ******************************************************************
    XBCTRL_OBJECT_DPADUP,
    XBCTRL_OBJECT_DPADDOWN,
    XBCTRL_OBJECT_DPADLEFT,
    XBCTRL_OBJECT_DPADRIGHT,
    XBCTRL_OBJECT_BACK,
    XBCTRL_OBJECT_START,
    XBCTRL_OBJECT_LTHUMB,
    XBCTRL_OBJECT_RTHUMB,
    // ******************************************************************
    // * Total number of components
    // ******************************************************************
    XBCTRL_OBJECT_COUNT
};

// ******************************************************************
// * Maximum number of devices allowed
// ******************************************************************
#define XBCTRL_MAX_DEVICES XBCTRL_OBJECT_COUNT

// ******************************************************************
// * Xbox Controller Object Config
// ******************************************************************
struct XBCtrlObjectCfg
{
    bool operator==(const XBCtrlObjectCfg&) const = default;
    int dwDevice = -1; // offset into m_InputDevice
    int dwInfo = -1;   // extended information, depending on dwFlags
    int dwFlags = 0;   // flags explaining the data format
};

// ******************************************************************
// * class: XBController
// ******************************************************************
struct XBControllerSettings
{
    bool operator==(const XBControllerSettings&) const = default;
    char m_DeviceName[XBCTRL_MAX_DEVICES][260]{};
    XBCtrlObjectCfg m_ObjectConfig[XBCTRL_OBJECT_COUNT]{};
};

// ******************************************************************
// * Device Flags
// ******************************************************************
#define DEVICE_FLAG_JOYSTICK    (1u << 0u)
#define DEVICE_FLAG_KEYBOARD    (1u << 1u)
#define DEVICE_FLAG_MOUSE       (1u << 2u)
#define DEVICE_FLAG_AXIS        (1u << 3u)
#define DEVICE_FLAG_BUTTON      (1u << 4u)
#define DEVICE_FLAG_POSITIVE    (1u << 5u)
#define DEVICE_FLAG_NEGATIVE    (1u << 6u)
#define DEVICE_FLAG_MOUSE_CLICK (1u << 7u)
#define DEVICE_FLAG_MOUSE_LX    (1u << 8u)
#define DEVICE_FLAG_MOUSE_LY    (1u << 9u)
#define DEVICE_FLAG_MOUSE_LZ    (1u << 10u)

struct XBVideoSettings
{
    bool operator==(const XBVideoSettings&) const = default;
    char m_szVideoResolution[100]{ "Automatic (Default)" };
    std::uint32_t m_dwDisplayAdapter{};
    std::uint32_t m_dwDirect3DDevice{};
    std::int32_t m_bFullscreen{};
    std::int32_t m_bVSync{};
};

static_assert(sizeof(XBVideoSettings) == 116);
static_assert(sizeof(XBControllerSettings) == 24 * (260 + 12));

namespace cxbx
{
struct DeviceSettings
{
    XBVideoSettings video;
    XBControllerSettings controller;
    bool operator==(const DeviceSettings&) const = default;
};

// Offsets are the serialized DirectInput layout on the original Windows host.
inline bool ValidMapping(const XBCtrlObjectCfg& mapping)
{
    const int flags = mapping.dwFlags;
    const int offset = mapping.dwInfo;
    if(mapping.dwDevice < 0 || mapping.dwDevice >= XBCTRL_MAX_DEVICES || offset < 0)
    {
        return false;
    }
    if(flags == DEVICE_FLAG_KEYBOARD)
    {
        return offset < 256;
    }
    if(flags == (DEVICE_FLAG_MOUSE | DEVICE_FLAG_MOUSE_CLICK))
    {
        return offset < 8;
    }
    if(flags == (DEVICE_FLAG_JOYSTICK | DEVICE_FLAG_BUTTON))
    {
        return offset >= 48 &&
               offset < 80;
    }
    const int direction = flags & (DEVICE_FLAG_POSITIVE | DEVICE_FLAG_NEGATIVE);
    if((direction != DEVICE_FLAG_POSITIVE && direction != DEVICE_FLAG_NEGATIVE) ||
       offset % 4 != 0)
    {
        return false;
    }
    const int axis = flags & ~direction;
    return (axis == (DEVICE_FLAG_JOYSTICK | DEVICE_FLAG_AXIS) &&
            offset <= 20) ||
           (axis == (DEVICE_FLAG_MOUSE | DEVICE_FLAG_AXIS) &&
            offset <= 8);
}

} // namespace cxbx
