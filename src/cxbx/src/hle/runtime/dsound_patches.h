// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_DSOUND_PATCHES_H
#define CXBX_DSOUND_PATCHES_H

#include "core/xbe.h"

void EmuInstallDsoundApuAccountingPatch(Xbe::Header* pXbeHeader);
void EmuInstallDsoundApuContextReleasePatch(Xbe::Header* pXbeHeader);
void EmuInstallDsoundApuDestructorPatch(Xbe::Header* pXbeHeader);
void EmuWriteBytes(uint32 Address, const uint08* Bytes, uint32 Count);

#endif
