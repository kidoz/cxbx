// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef CXBX_KERNEL_DEFERRED_CALLS_H
#define CXBX_KERNEL_DEFERRED_CALLS_H

// Include after the Xbox kernel declarations.
struct EmuInterruptScope
{
    explicit EmuInterruptScope(UCHAR level);
    ~EmuInterruptScope();
    EmuInterruptScope(const EmuInterruptScope&) = delete;
    EmuInterruptScope& operator=(const EmuInterruptScope&) = delete;

  private:
    UCHAR previous;
};

UCHAR EmuSetCurrentIrql(UCHAR level);
void EmuDispatchPendingDpc();
bool EmuQueueDpc(xboxkrnl::PKDPC dpc, void* first, void* second);

#endif // CXBX_KERNEL_DEFERRED_CALLS_H
