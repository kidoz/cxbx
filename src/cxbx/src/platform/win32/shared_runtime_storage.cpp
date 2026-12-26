// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->platform->win32->shared_runtime_storage.cpp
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
#define _CXBXKRNL_INTERNAL
#define _XBOXKRNL_LOCAL_

#include "emulation_runtime.h"
#include "shared_runtime_storage.h"
#include "device_preferences.h"

#undef FIELD_OFFSET // prevent macro redefinition warnings
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <new>

// ******************************************************************
// * exported globals
// ******************************************************************
CXBXKRNL_API EmuShared* g_EmuShared = NULL;
CXBXKRNL_API int g_EmuSharedRefCount = 0;

// ******************************************************************
// * static/global
// ******************************************************************
HANDLE hMapObject = NULL;

// The guest process opts out of persisting configuration at exit (see
// EmuShared::DisablePersist below).
static bool g_EmuSharedPersistDisabled = false;
static cxbx::DeviceSettings initialSettings;

// ******************************************************************
// * func: EmuShared::EmuSharedInit
// ******************************************************************
CXBXKRNL_API void EmuShared::Init()
{
    if(hMapObject != nullptr)
    {
        return;
    }

    // Only the generated executable receives the launcher's explicit handle
    // list. A normal launcher or standalone process has private configuration.
    const char* command = GetCommandLineA();
    const char* end = command[0] == '"' ? strchr(command + 1, '"') : nullptr;
    constexpr char marker[] = "\" --cxbx-session=";
    const bool guest = end && strncmp(end, marker, sizeof(marker) - 1) == 0;
    if(guest)
    {
        const char* value = end + sizeof(marker) - 1;
        char* tail = nullptr;
        const auto handle = std::strtoul(value, &tail, 10);
        if(handle == 0 || !tail || *tail != '\0')
        {
            EmuCleanup("Invalid launch mapping.");
            return;
        }
        hMapObject = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle));
        SetHandleInformation(hMapObject, HANDLE_FLAG_INHERIT, 0);
        g_EmuSharedPersistDisabled = true;
    }
    else
    {
        hMapObject = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                        sizeof(EmuShared), nullptr);
    }
    if(!hMapObject)
    {
        EmuCleanup("Could not create runtime mapping.");
        return;
    }

    // ******************************************************************
    // * Memory map this file
    // ******************************************************************
    {
        // Prefer a high base: the default view lands in the lowest free 64 KiB
        // region (observed at 0x000E0000), squarely inside guest address space
        // that a self-relocating title (EvolutionX) legitimately re-allocates
        // over -- and a mapped view can be neither released nor made writable
        // for the guest by the XBE-image alias path. Each candidate is only a
        // preference; fall back to letting the OS choose.
        const void* PreferredBases[] = {
            (void*)0x7F000000,
            (void*)0x7E000000,
            (void*)0x7D000000,
            NULL,
        };
        for(unsigned i = 0; i < sizeof(PreferredBases) / sizeof(PreferredBases[0]); i++)
        {
            g_EmuShared = (EmuShared*)MapViewOfFileEx(
                hMapObject,     // object to map view of
                FILE_MAP_WRITE, // read/write access
                0,              // high offset:  map from
                0,              // low offset:   beginning
                sizeof(EmuShared),
                (LPVOID)PreferredBases[i]);
            if(g_EmuShared != NULL)
                break;
        }

        if(g_EmuShared == NULL)
            EmuCleanup("Could not map view of shared memory!");
    }

    // ******************************************************************
    // * Executed only on first initialization of shared memory
    // ******************************************************************
    if(!guest)
    {
        g_EmuSharedPersistDisabled = false;
        new(g_EmuShared) EmuShared();
        cxbx::DeviceSettings settings;
        try
        {
            const auto file = cxbx::frontend::DevicePreferencesFile();
            const auto* custom = std::getenv("CXBX_CONFIG_DIR");
            std::error_code error;
            if(std::filesystem::exists(file, error))
            {
                cxbx::frontend::ReadDevicePreferences(file, settings);
            }
            else if(!error && (!custom || !*custom))
            {
                // Import existing Windows profiles until the first change.
                XBController ctrl;
                ctrl.Load("Software\\cxbx\\XBController");
                settings.controller = static_cast<const XBControllerSettings&>(ctrl);
                XBVideo video;
                video.Load("Software\\cxbx\\XBVideo");
                settings.video = static_cast<const XBVideoSettings&>(video);
            }
        }
        catch(const std::exception& error)
        {
            std::fprintf(stderr, "Unable to load device preferences (%s)\n", error.what());
        }
        initialSettings = settings;
        g_EmuShared->m_XBVideo = settings.video;
        g_EmuShared->m_XBController = settings.controller;
    }

    g_EmuSharedRefCount++;
}

// ******************************************************************
// * func: EmuShared::DisablePersist
// ******************************************************************
CXBXKRNL_API void EmuShared::DisablePersist()
{
    g_EmuSharedPersistDisabled = true;
}

// ******************************************************************
// * func: EmuSharedCleanup
// ******************************************************************
CXBXKRNL_API void EmuShared::Cleanup()
{
    if(!g_EmuShared || g_EmuSharedRefCount == 0)
    {
        return;
    }
    --g_EmuSharedRefCount;

    // A guest borrows the launch snapshot. Only the launcher owns settings
    // persistence and smoke tests opt out before opening dialogs.
    if(!g_EmuSharedPersistDisabled)
    {
        g_EmuShared->~EmuShared();
    }
    UnmapViewOfFile(g_EmuShared);
    CloseHandle(hMapObject);
    g_EmuShared = nullptr;
    hMapObject = nullptr;
}

// ******************************************************************
// * Constructor
// ******************************************************************
CXBXKRNL_API EmuShared::EmuShared()
{
    m_ContiguousWindowBase = 0;
    m_ContiguousWindowSize = 0;
}

// ******************************************************************
// * Deconstructor
// ******************************************************************
CXBXKRNL_API EmuShared::~EmuShared()
{
    const cxbx::DeviceSettings current{ m_XBVideo, m_XBController };
    if(current != initialSettings)
    {
        try
        {
            cxbx::frontend::WriteDevicePreferences(cxbx::frontend::DevicePreferencesFile(), current);
        }
        catch(const std::exception& error)
        {
            std::fprintf(stderr, "Unable to save device preferences (%s)\n", error.what());
        }
    }
}
