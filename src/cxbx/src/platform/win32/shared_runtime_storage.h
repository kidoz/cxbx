// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->platform->win32->shared_runtime_storage.h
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
#ifndef EMUSHARED_H
#define EMUSHARED_H

#include "cxbx.h"
#include "xbox_controller.h"
#include "xbox_video.h"

#include <memory.h>
#include <type_traits>

// ******************************************************************
// * EmuShared : Shared memory
// ******************************************************************
class EmuShared : public Mutex
{
  public:
    // ******************************************************************
    // * Constructor / Deconstructor
    // ******************************************************************
    CXBXKRNL_API EmuShared();
    CXBXKRNL_API ~EmuShared();

    // ******************************************************************
    // * Each process needs to call this to initialize shared memory
    // ******************************************************************
    CXBXKRNL_API static void Init();

    // ******************************************************************
    // * Each process needs to call this to cleanup shared memory
    // ******************************************************************
    CXBXKRNL_API static void Cleanup();

    // ******************************************************************
    // * The guest process calls this so Cleanup does not persist
    // * configuration (registry writes are the launcher's job, and the
    // * guest's Cxbx.dll data may have been stomped by title code)
    // ******************************************************************
    CXBXKRNL_API static void DisablePersist();

    // ******************************************************************
    // * Xbox Video Accessors
    // ******************************************************************
    CXBXKRNL_API void GetXBVideo(XBVideo* video)
    {
        Lock();
        static_cast<XBVideoSettings&>(*video) = m_XBVideo;
        Unlock();
    }
    CXBXKRNL_API void SetXBVideo(const XBVideo* video)
    {
        Lock();
        m_XBVideo = static_cast<const XBVideoSettings&>(*video);
        Unlock();
    }

    // ******************************************************************
    // * Xbox Controller Accessors
    // ******************************************************************
    CXBXKRNL_API void GetXBController(XBController* ctrl)
    {
        Lock();
        static_cast<XBControllerSettings&>(*ctrl) = m_XBController;
        Unlock();
    }
    CXBXKRNL_API void SetXBController(const XBController* ctrl)
    {
        Lock();
        m_XBController = static_cast<const XBControllerSettings&>(*ctrl);
        Unlock();
    }

    // ******************************************************************
    // * Xbe Path Accessors
    // ******************************************************************
    // Called only by the launcher before the new child's first instruction.
    void PrepareLaunch(EmuShared& configuration, const char* path, const char* dataRoot,
                       ULONG base, ULONG size, const char* disc, bool arenaReserved, bool heapReserved)
    {
        configuration.Lock();
        m_XBController = configuration.m_XBController;
        m_XBVideo = configuration.m_XBVideo;
        configuration.Unlock();
        strcpy_s(m_XbePath, path);
        strcpy_s(m_DataRoot, dataRoot);
        strcpy_s(m_DiscPath, disc);
        m_ContiguousWindowBase = base;
        m_ContiguousWindowSize = size;
        m_SystemMemoryReserved = arenaReserved;
        m_TitleHeapReserved = heapReserved;
    }
    bool SystemMemoryReserved() const { return m_SystemMemoryReserved != 0; }
    bool TitleHeapReserved() const { return m_TitleHeapReserved != 0; }
    void GetDiscPath(char (&path)[260]) const
    {
        memcpy(path, m_DiscPath, sizeof(path));
        path[259] = '\0';
    }
    void GetDataRoot(char (&path)[260]) const
    {
        memcpy(path, m_DataRoot, sizeof(path));
        path[259] = '\0';
    }
    CXBXKRNL_API void GetXbePath(char* path)
    {
        Lock();
        memcpy(path, m_XbePath, sizeof(m_XbePath));
        path[259] = '\0';
        Unlock();
    }
    CXBXKRNL_API void SetXbePath(const char* path)
    {
        Lock();
        strcpy_s(m_XbePath, path);
        Unlock();
    }

    // ******************************************************************
    // * Contiguous Xbox-RAM window accessors
    // ******************************************************************
    CXBXKRNL_API void GetContiguousWindow(ULONG* base, ULONG* size)
    {
        Lock();
        *base = m_ContiguousWindowBase;
        *size = m_ContiguousWindowSize;
        Unlock();
    }
    CXBXKRNL_API void SetContiguousWindow(ULONG base, ULONG size)
    {
        Lock();
        m_ContiguousWindowBase = base;
        m_ContiguousWindowSize = size;
        Unlock();
    }

  private:
    // ******************************************************************
    // * Shared configuration
    // ******************************************************************
    static_assert(std::is_trivially_copyable_v<XBControllerSettings>);
    XBControllerSettings m_XBController;
    static_assert(std::is_trivially_copyable_v<XBVideoSettings>);
    XBVideoSettings m_XBVideo;
    char m_XbePath[260]{};
    char m_DataRoot[260]{};
    // Largest free span below the 64 MiB Xbox RAM line that the launcher
    // reserved in the guest process; contiguous "physical" allocations are
    // committed from it.
    ULONG m_ContiguousWindowBase;
    ULONG m_ContiguousWindowSize;
    char m_DiscPath[260]{};
    ULONG m_SystemMemoryReserved = 0;
    ULONG m_TitleHeapReserved = 0;
};

// ******************************************************************
// * Exported Global Shared Memory Pointer
// ******************************************************************
extern CXBXKRNL_API EmuShared* g_EmuShared;
extern CXBXKRNL_API int g_EmuSharedRefCount;

#endif
