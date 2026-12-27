#define POINTER_64 __ptr64
#include "mmio_dispatch.h"
#include "core/environment.h"
#include "usb_ohci.h"
#include "core/trace.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>

static const ULONG EmuMmioRegisterSlotCount = 65536;

struct EmuMmioRegister
{
    ULONG Address;
    ULONG Value;
    bool Used;
};

static EmuMmioRegister g_EmuMmioRegisters[EmuMmioRegisterSlotCount] = {};

// PFIFO and PGRAPH touch many distinct registers in one packet. Keep a
// direct-mapped hint for each word in a PGRAPH method page. A collision
// only costs a table probe: always check the live register address.
static constexpr ULONG EmuMmioMemoCount = 2048;
static std::atomic<ULONG> g_EmuMmioMemoSlot[EmuMmioMemoCount] = {};

static auto& EmuMmioMemoEntry(ULONG Address)
{
    const ULONG Index = ((Address >> 2u) ^ (Address >> 13u)) & (EmuMmioMemoCount - 1);
    return g_EmuMmioMemoSlot[Index];
}

static ULONG EmuMmioMemoFind(ULONG Address, ULONG HashSlot)
{
    auto& Entry = EmuMmioMemoEntry(Address);
    const ULONG MemoSlot = Entry.load(std::memory_order_relaxed);
    if(g_EmuMmioRegisters[MemoSlot].Used && g_EmuMmioRegisters[MemoSlot].Address == Address)
    {
        return MemoSlot;
    }

    ULONG Index = HashSlot;
    for(ULONG i = 0; i < EmuMmioRegisterSlotCount; i++)
    {
        // The probe stops at the first empty slot, like the original walk:
        // entries are only ever appended, so an empty slot proves the address
        // is absent.
        if(!g_EmuMmioRegisters[Index].Used)
        {
            break;
        }
        if(g_EmuMmioRegisters[Index].Address == Address)
        {
            Entry.store(Index, std::memory_order_relaxed);
            break;
        }
        Index = (Index + 1) & (EmuMmioRegisterSlotCount - 1);
    }
    return Index;
}

bool EmuLookupMmioRegister(ULONG Address, ULONG* Value)
{
    const ULONG Slot = (Address >> 2u) & (EmuMmioRegisterSlotCount - 1);
    const ULONG Index = EmuMmioMemoFind(Address, Slot);

    if(g_EmuMmioRegisters[Index].Used && g_EmuMmioRegisters[Index].Address == Address)
    {
        if(Value != NULL)
        {
            *Value = g_EmuMmioRegisters[Index].Value;
        }

        return true;
    }

    return false;
}

void EmuStoreMmioRegister(ULONG Address, ULONG Value)
{
    const ULONG Slot = (Address >> 2u) & (EmuMmioRegisterSlotCount - 1);
    const ULONG Index = EmuMmioMemoFind(Address, Slot);

    if(g_EmuMmioRegisters[Index].Used && g_EmuMmioRegisters[Index].Address == Address)
    {
        g_EmuMmioRegisters[Index].Value = Value;
        return;
    }

    if(!g_EmuMmioRegisters[Index].Used)
    {
        g_EmuMmioRegisters[Index].Address = Address;
        g_EmuMmioRegisters[Index].Value = Value;
        g_EmuMmioRegisters[Index].Used = true;
        EmuMmioMemoEntry(Address).store(Index, std::memory_order_relaxed);
        return;
    }

    printf("Emu (0x%X): MMIO register cache exhausted at 0x%.08lX.\n",
           cxbx::trace::HostThreadId(), Address);
    fflush(stdout);
}

bool EmuIsMmioAddress(ULONG Address)
{
    return EmuNv2aIsMmioAddress(Address) || EmuUsb0IsMmioAddress(Address) ||
           EmuApuIsMmioAddress(Address) || EmuAciIsMmioAddress(Address) ||
           EmuNvnetIsMmioAddress(Address);
}

bool EmuMmioTraceEnabled()
{
    static bool Enabled = cxbx::platform::HasEnvironment("CXBX_MMIO_TRACE");
    return Enabled;
}

// Unimplemented device-MMIO catch-all. A faulting access to hardware-MMIO space
// that no device model (NV2A, USB0, ...) backs is logged and stubbed (reads -> 0,
// writes ignored) instead of crashing the title. This mirrors the kernel warned
// trap: the title survives to reveal the *next* device it needs, and the log
// names the exact address (e.g. the NIC at 0xFEF00000, USB1 at 0xFED08000).
// Set CXBX_STUB_UNHANDLED_MMIO=0 to restore crash-on-unhandled-MMIO when
// isolating a specific device.
#ifndef CXBX_STUB_UNHANDLED_MMIO
#define CXBX_STUB_UNHANDLED_MMIO 1
#endif

// Xbox hardware device / flash MMIO region, above the NV2A aperture (0xFD...).
// Kept high so genuine null/wild-pointer bugs (low addresses) still crash.
static const ULONG EmuStubMmioBase = 0xFE000000;
static const ULONG EmuStubMmioEnd = 0xFEFFFFFF;

bool EmuIsStubMmioAddress(ULONG Address)
{
#if CXBX_STUB_UNHANDLED_MMIO
    return Address >= EmuStubMmioBase && Address <= EmuStubMmioEnd;
#else
    (void)Address;
    return false;
#endif
}

static ULONG EmuStubMmioRead(ULONG Address)
{
    printf("Emu (0x%X): *UNIMPLEMENTED MMIO* read 0x%.08lX -> 0\n",
           cxbx::trace::HostThreadId(), Address);
    fflush(stdout);
    return 0;
}

static void EmuStubMmioWrite(ULONG Address, ULONG Value)
{
    printf("Emu (0x%X): *UNIMPLEMENTED MMIO* write 0x%.08lX = 0x%.08lX (ignored)\n",
           cxbx::trace::HostThreadId(), Address, Value);
    fflush(stdout);
}

ULONG EmuReadMmio(ULONG Address, ULONG Size)
{
    cxbx::trace::RecordBinary(cxbx::trace::Event::MmioAccess,
                              static_cast<std::uint32_t>(Address));
    ULONG AlignedAddress = Address & ~3;

    ULONG Value;
    if(EmuUsb0IsMmioAddress(AlignedAddress))
    {
        Value = EmuUsb0ReadRegister32(AlignedAddress);
    }
    else if(EmuApuIsMmioAddress(AlignedAddress))
    {
        Value = EmuApuReadRegister32(AlignedAddress);
    }
    else if(EmuAciIsMmioAddress(AlignedAddress))
    {
        Value = EmuAciReadRegister32(AlignedAddress);
    }
    else if(EmuNvnetIsMmioAddress(AlignedAddress))
    {
        Value = EmuNvnetReadRegister32(AlignedAddress);
    }
    else if(EmuNv2aIsMmioAddress(AlignedAddress))
    {
        Value = EmuNv2aReadRegister32(AlignedAddress);
    }
    else
    {
        Value = EmuStubMmioRead(AlignedAddress);
    }

    ULONG Shift = (Address & 3u) * 8;

    if(Size == 1)
    {
        Value = (Value >> Shift) & 0xFFu;
    }
    else if(Size == 2)
    {
        Value = (Value >> Shift) & 0xFFFFu;
    }

    // One value-carrying line per read regardless of which opcode decoder
    // serviced it — the per-site traces name the access shape but omit the
    // value, which is exactly what's needed to spot a failed guest poll.
    if(EmuMmioTraceEnabled())
    {
        printf("Emu (0x%X): MMIO rd%lu 0x%.08lX -> 0x%.08lX\n",
               cxbx::trace::HostThreadId(), Size, Address, Value);
        fflush(stdout);
    }

    return Value;
}

void EmuWriteMmio(ULONG Address, ULONG Size, ULONG Value)
{
    cxbx::trace::RecordBinary(cxbx::trace::Event::MmioAccess,
                              static_cast<std::uint32_t>(Address));
    ULONG AlignedAddress = Address & ~3;

    if(EmuAciIsMmioAddress(Address))
    {
        EmuAciWriteRegister(Address, Size, Value);
        return;
    }

    if(Size == 1 || Size == 2)
    {
        ULONG OldValue = EmuReadMmio(AlignedAddress, 4);
        ULONG Shift = (Address & 3u) * 8;
        ULONG Mask = (Size == 1 ? 0xFF : 0xFFFF) << Shift;
        Value = (OldValue & ~Mask) | ((Value & (Size == 1 ? 0xFF : 0xFFFF)) << Shift);
        Address = AlignedAddress;
    }

    if(EmuUsb0IsMmioAddress(Address))
    {
        EmuUsb0WriteRegister32(Address, Value);
        return;
    }

    if(EmuApuIsMmioAddress(Address))
    {
        EmuApuWriteRegister32(Address, Value);
        return;
    }

    if(EmuNvnetIsMmioAddress(Address))
    {
        EmuNvnetWriteRegister32(Address, Value);
        return;
    }

    if(!EmuNv2aIsMmioAddress(Address))
    {
        EmuStubMmioWrite(Address, Value);
        return;
    }

    EmuNv2aWriteRegister32(Address, Value);
}
