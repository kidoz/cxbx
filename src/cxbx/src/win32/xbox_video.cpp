// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->Win32->xbox_video.cpp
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
#include "xbox_video.h"

#include <cstdio>

// ******************************************************************
// * func: XBVideo::XBVideo
// ******************************************************************
XBVideo::XBVideo()
{
    strcpy(m_szVideoResolution, "Automatic (Default)");
}

// ******************************************************************
// * func: XBVideo::~XBVideo
// ******************************************************************
XBVideo::~XBVideo()
{
}

// ******************************************************************
// * func: XBVideo::Load
// ******************************************************************
void XBVideo::Load(const char* szRegistryKey)
{
    // ******************************************************************
    // * Load Configuration from Registry
    // ******************************************************************
    {
        HKEY hKey;
        if(RegOpenKeyExA(HKEY_CURRENT_USER, szRegistryKey, 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS)
        {
            char resolution[sizeof(m_szVideoResolution)]{};
            DWORD size = sizeof(resolution);
            if(RegGetValueA(hKey, nullptr, "VideoResolution", RRF_RT_REG_SZ,
                            nullptr, resolution, &size) == ERROR_SUCCESS && resolution[0])
            {
                SetVideoResolution(resolution);
            }
            const auto number = [hKey](const char* name) -> DWORD
            {
                DWORD value = 0;
                DWORD bytes = sizeof(value);
                if(RegGetValueA(hKey, nullptr, name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) != ERROR_SUCCESS ||
                   bytes != sizeof(value))
                {
                    return 0;
                }
                return value;
            };
            m_dwDisplayAdapter = number("DisplayAdapter");
            m_dwDirect3DDevice = number("Direct3DDevice");
            m_bFullscreen = number("Fullscreen") == 1;
            m_bVSync = number("VSync") == 1;
            RegCloseKey(hKey);
        }
    }
}

// ******************************************************************
// * func: XBVideo::Save
// ******************************************************************
void XBVideo::Save(const char* szRegistryKey)
{
    // ******************************************************************
    // * Save Configuration to Registry
    // ******************************************************************
    {
        DWORD dwDisposition, dwType, dwSize;
        HKEY hKey;

        if(RegCreateKeyEx(HKEY_CURRENT_USER, szRegistryKey, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, NULL, &hKey, &dwDisposition) == ERROR_SUCCESS)
        {
            int v = 0;

            dwType = REG_SZ;
            dwSize = static_cast<DWORD>(strlen(m_szVideoResolution) + 1);
            RegSetValueEx(hKey, "VideoResolution", 0, dwType, (PBYTE)m_szVideoResolution, dwSize);

            dwType = REG_DWORD;
            dwSize = sizeof(DWORD);
            RegSetValueEx(hKey, "DisplayAdapter", 0, dwType, (PBYTE)&m_dwDisplayAdapter, dwSize);

            dwType = REG_DWORD;
            dwSize = sizeof(DWORD);
            RegSetValueEx(hKey, "Direct3DDevice", 0, dwType, (PBYTE)&m_dwDirect3DDevice, dwSize);

            dwType = REG_DWORD;
            dwSize = sizeof(DWORD);
            RegSetValueEx(hKey, "Fullscreen", 0, dwType, (PBYTE)&m_bFullscreen, dwSize);

            dwType = REG_DWORD;
            dwSize = sizeof(DWORD);
            RegSetValueEx(hKey, "VSync", 0, dwType, (PBYTE)&m_bVSync, dwSize);

            RegCloseKey(hKey);
        }
    }
}
