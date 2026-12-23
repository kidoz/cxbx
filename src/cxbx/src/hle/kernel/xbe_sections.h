#pragma once

#include "core/xbe.h"

bool EmuInitializeXbeSections(const Xbe::Header& image, uint08* shadow, uint32 shadowSize,
                              Xbe::SectionHeader* sections);
bool EmuChangeSectionReference(void* section, bool load);
