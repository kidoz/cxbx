// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_KERNEL_DISPATCHER_WAIT_H
#define CXBX_KERNEL_DISPATCHER_WAIT_H

// Include after the Xbox kernel declarations.
#include "guest_dispatcher.h"

cxbx::kernel::GuestDispatcher<xboxkrnl::DISPATCHER_HEADER>& EmuDispatcher();
void EmuInitializeListHead(xboxkrnl::LIST_ENTRY* list);
void EmuInitializeDispatcherHeader(xboxkrnl::DISPATCHER_HEADER* header, UCHAR type, LONG signalState);

#endif // CXBX_KERNEL_DISPATCHER_WAIT_H
