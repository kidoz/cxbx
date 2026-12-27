// ******************************************************************
// *
// *    .,-:::::    .,::      .::::::::.    .,::      .:
// *  ,;;;'````'    `;;;,  .,;;  ;;;'';;'   `;;;,  .,;;
// *  [[[             '[[,,[['   [[[__[[\.    '[[,,[['
// *  $$$              Y$$$P     $$""""Y$$     Y$$$P
// *  `88bo,__,o,    oP"``"Yo,  _88o,,od8P   oP"``"Yo,
// *    "YUMMMMMP",m"       "Mm,""YUMMMP" ,m"       "Mm,
// *
// *   cxbx->win32->cxbxkrnl->fs_emulation.h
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
#ifndef EMUFS_H
#define EMUFS_H

#include "core/xbe.h"
#include "core/profile_clock.h"
#include <cstdint>

#undef FIELD_OFFSET
#include <windows.h>

// Installation preserves the host thread ID until guest entry. Each worker
// owns its TLS storage until EmuCleanupFS.
void EmuGenerateFS(Xbe::TLS* image, void* data, std::uint32_t requested = 0);
void EmuCleanupFS();
void EmuInitFS();
void EmuSwapFS();
bool EmuIsXboxFS();
void EmuFsSwapEnsureRole(bool xbox);
bool EmuGuestDpcActive();
void EmuResetGuestIrql();
void* EmuExceptionChain();

void* EmuGetCurrentThread();
void EmuAdjustCurrentThreadKernelApcDisable(long delta);
long EmuGetThreadKernelApcDisable(DWORD threadId);

extern bool g_bEmuFSUnavailable;
extern bool g_bEmuFSContentSwap;
extern bool g_EmuSeparateIrql;
extern uint32 EmuAutoSleepRate;

struct EmuGuestTiming
{
    bool enabled;
    cxbx::ProfileTime elapsed;
    unsigned returns;
};
EmuGuestTiming EmuTakeGuestTiming();

#endif
