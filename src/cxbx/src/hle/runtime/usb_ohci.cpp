#include "usb_ohci.h"
#include "core/environment.h"
#include "core/xid_input_report.h"
#include "core/usb_options.h"
#include "core/usb_gamepad.h"
#include "usb_memory.h"
#include <algorithm>
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

// MMIO and the frame thread share port, interrupt and transfer state.
// A guest memory access may re-enter MMIO through the exception handler.
static std::recursive_mutex controllerMutex;

static const std::uint32_t EmuUsb0MmioBase = 0xFED00000u;
static const std::uint32_t EmuUsb0MmioEnd = 0xFED00000u + 0x00000FFF;
static const std::uint32_t EmuUsbOhciRevision = 0x00000010;
// OHCI host-controller registers the root-hub model reacts to (offsets from the
// USB0 MMIO base). HcCommandStatus's reset bit self-clears; the four
// HcRhPortStatus registers implement real read/write-to-clear semantics so the
// guest's port poll terminates instead of spinning on stale change bits.
static const std::uint32_t EmuUsbHcCommandStatus = 0x00000008;
static const std::uint32_t EmuUsbHcCommandStatusReset = 0x00000001; // HCR (self-clearing)
static const std::uint32_t EmuUsbHcRhDescriptorA = 0x00000048;
static const std::uint32_t EmuUsbHcRhPortStatus0 = 0x00000054;
static const std::uint32_t EmuUsbPortCount = 4;
// HcRhDescriptorA carries the downstream-port count in its low byte. The field
// is read-only on real hardware, but this model only had a write-through cache
// behind the offset, so it read back as 0 -- and a driver that does
// "ports = roothub_a & RH_A_NDP" (the stock OHCI hub scan) then believes the
// controller has no ports and never looks at HcRhPortStatus again. Report the
// port count this model actually implements. NPS/NOCP advertise always-on power
// and no over-current reporting, and POTPGT stays 0 so the driver's
// power-on-to-power-good delay is a no-op.
static const std::uint32_t EmuUsbRhDescriptorANdpMask = 0x000000FF;
static const std::uint32_t EmuUsbRhDescriptorANps = 1u << 9u;   // NoPowerSwitching
static const std::uint32_t EmuUsbRhDescriptorANocp = 1u << 12u; // NoOverCurrentProtection
// HcRhPortStatus bit fields.
static const std::uint32_t EmuUsbPortCCS = 1u << 0u;   // CurrentConnectStatus
static const std::uint32_t EmuUsbPortPES = 1u << 1u;   // PortEnableStatus
static const std::uint32_t EmuUsbPortPRS = 1u << 4u;   // PortResetStatus
static const std::uint32_t EmuUsbPortPPS = 1u << 8u;   // PortPowerStatus
static const std::uint32_t EmuUsbPortCSC = 1u << 16u;  // ConnectStatusChange
static const std::uint32_t EmuUsbPortPESC = 1u << 17u; // PortEnableStatusChange
static const std::uint32_t EmuUsbPortPSSC = 1u << 18u; // PortSuspendStatusChange
static const std::uint32_t EmuUsbPortOCIC = 1u << 19u; // OverCurrentIndicatorChange
static const std::uint32_t EmuUsbPortPRSC = 1u << 20u; // PortResetStatusChange
static const std::uint32_t EmuUsbPortChangeMask =
    EmuUsbPortCSC | EmuUsbPortPESC | EmuUsbPortPSSC | EmuUsbPortOCIC | EmuUsbPortPRSC;
static std::uint32_t g_EmuUsb0PortStatus[EmuUsbPortCount] = { 0, 0, 0, 0 };
// Ticks/polls remaining before an in-progress port reset (PRS high) completes.
static std::uint32_t g_EmuUsb0PortResetTicks[EmuUsbPortCount] = { 0, 0, 0, 0 };
// HcInterruptStatus (write-1-to-clear) + the frame counter, so a synthesized SOF
// interrupt can be raised for the guest USB ISR and acknowledged by it.
static const std::uint32_t EmuUsbHcInterruptStatus = 0x0000000C;
static const std::uint32_t EmuUsbHcInterruptEnable = 0x00000010;
static const std::uint32_t EmuUsbHcInterruptDisable = 0x00000014;
static const std::uint32_t EmuUsbHcFmNumber = 0x0000003C;
static const std::uint32_t EmuUsbIntStatusSF = 1u << 2u;   // StartOfFrame
static const std::uint32_t EmuUsbIntStatusRHSC = 1u << 6u; // RootHubStatusChange
static const std::uint32_t EmuUsbIntMIE = 1u << 31u;       // MasterInterruptEnable
static std::uint32_t g_EmuUsb0IntStatus = 0;
static std::uint32_t g_EmuUsb0IntEnable = 0;
static std::uint32_t g_EmuUsb0FmNumber = 0;
// Registers and bits the transfer-descriptor engine reacts to. HcControl gates
// list processing (functional state + per-list enables); HcCommandStatus's
// list-filled bits are consumed when the engine services the lists; the HCCA
// receives the per-frame number and the retired-TD done head.
static const std::uint32_t EmuUsbHcControl = 0x00000004;
static const std::uint32_t EmuUsbHcControlPle = 1u << 2u;
static const std::uint32_t EmuUsbHcControlCle = 1u << 4u;
static const std::uint32_t EmuUsbHcControlBle = 1u << 5u;
static const std::uint32_t EmuUsbHcControlHcfsMask = 3u << 6u;
static const std::uint32_t EmuUsbHcControlHcfsOperational = 2u << 6u;
static const std::uint32_t EmuUsbHcCommandStatusClf = 1u << 1u;
static const std::uint32_t EmuUsbHcCommandStatusBlf = 1u << 2u;
static const std::uint32_t EmuUsbHcHcca = 0x00000018;
static const std::uint32_t EmuUsbHcControlHeadEd = 0x00000020;
static const std::uint32_t EmuUsbHcBulkHeadEd = 0x00000028;
static const std::uint32_t EmuUsbIntStatusWDH = 1u << 1u; // WritebackDoneHead
static const std::uint32_t EmuUsbHccaFrameNumberOffset = 0x80;
static const std::uint32_t EmuUsbHccaDoneHeadOffset = 0x84;

static void EmuUsb0RunTransferEngine(bool tick = false);

// An OHCI interrupt is asserted only for sources the driver has UNMASKED (and
// only while the master enable is set). Raising a masked source livelocks the
// guest: its ISR reads HcInterruptStatus & HcInterruptEnable, finds nothing it
// owns, returns "not mine" WITHOUT acknowledging -- so the source stays
// pending and the next delivery repeats it forever. EvolutionX enables RHSC
// only (0x40, it is waiting for a controller to be plugged in) and spun ~2600
// times per run against an unconditional start-of-frame.
static bool EmuUsb0InterruptPending()
{
    if((g_EmuUsb0IntEnable & EmuUsbIntMIE) == 0)
        return false;

    return (g_EmuUsb0IntStatus & g_EmuUsb0IntEnable & ~EmuUsbIntMIE) != 0;
}

// The opt-in HID gamepad uses the same root hub as the XID devices.
static int EmuUsb0ConfiguredConnectPorts()
{
    static const int count = []() -> int
    {
        if(cxbx::usb::HidEnabled())
            return 1;
        char value[32]{};
        const auto ports = cxbx::platform::ReadOption("CXBX_USB_CONNECT", value) ? std::strtoul(value, nullptr, 0) : 0;
        return static_cast<int>(ports < EmuUsbPortCount ? ports : EmuUsbPortCount);
    }();
    return count;
}

static void EmuUsb0MaybeSyntheticConnect(void)
{
    const int ConfiguredPorts = EmuUsb0ConfiguredConnectPorts();

    for(int Port = 0; Port < ConfiguredPorts; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortCCS) == 0)
        {
            g_EmuUsb0PortStatus[Port] |= EmuUsbPortCCS | EmuUsbPortCSC | EmuUsbPortPPS;
            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 synthetic connect on port %d (CCS+CSC set).\n",
                         UsbThreadId(), Port);
            std::fflush(UsbTraceStream());
        }
    }
}

// RHSC is a level source: the root hub keeps requesting attention while any
// port change bit is uncleared, so re-assert it until the guest's write-1-to-
// clear handshake empties the change bits. This is what walks the driver's
// state machine forward (connect CSC -> its port reset completes with PRSC ->
// second interrupt -> reset handling) without any timer of its own.
static void EmuUsb0UpdateRhscSource(void)
{
    for(std::uint32_t Port = 0; Port < EmuUsbPortCount; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortChangeMask) != 0)
        {
            g_EmuUsb0IntStatus |= EmuUsbIntStatusRHSC;
            break;
        }
    }
}

// A bus reset takes ~10 ms on real hardware, during which the port reads as
// disabled with PRS high; the completion then ENABLES the port and raises
// PRSC. Model that as PRS held for a couple of ticks/polls before completing.
// Completing instantly inside the SetPortReset write broke EvolutionX: its
// init wiggles reset+disable write pairs (no reads in between), so an instant
// completion let the trailing ClearPortEnable land after the reset and its ISR
// then found PRSC on a DISABLED port -- a dead port to its hub logic. On
// hardware the disable write is a no-op while the reset is still running.
static void EmuUsb0AdvancePortResets(void)
{
    for(std::uint32_t Port = 0; Port < EmuUsbPortCount; ++Port)
    {
        if((g_EmuUsb0PortStatus[Port] & EmuUsbPortPRS) == 0)
        {
            continue;
        }
        if(g_EmuUsb0PortResetTicks[Port] > 0)
        {
            --g_EmuUsb0PortResetTicks[Port];
            continue;
        }
        g_EmuUsb0PortStatus[Port] =
            (g_EmuUsb0PortStatus[Port] | EmuUsbPortPES | EmuUsbPortPRSC) &
            ~EmuUsbPortPRS;
        std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 port %u reset complete (PES+PRSC).\n",
                     UsbThreadId(), Port);
        std::fflush(UsbTraceStream());
    }
}

// Raise a USB start-of-frame interrupt source (called from the USB delivery
// thread just before it invokes the connected level-1 ISR). The frame counter
// advances regardless -- it is a free-running counter on hardware, readable
// whether or not SOF interrupts are enabled.
void EmuUsb0SignalInterrupt(void (*service)())
{
    // This tick is the one host-FS context the transfer engine reliably runs
    // from, so it is where the stub gamepad's input reports are refreshed
    // (polling the host XInput backend is not safe from a guest thread's MMIO
    // exception path).
    const int ConnectedPorts = EmuUsb0ConfiguredConnectPorts();
    if(ConnectedPorts > 0)
    {
        EmuXidRefreshInputReports((std::uint32_t)ConnectedPorts);
    }

    std::unique_lock lock(controllerMutex);
    g_EmuUsb0FmNumber = (g_EmuUsb0FmNumber + 1) & 0xFFFFu;

    if((g_EmuUsb0IntEnable & EmuUsbIntStatusSF) != 0)
        g_EmuUsb0IntStatus |= EmuUsbIntStatusSF;

    EmuUsb0MaybeSyntheticConnect();
    EmuUsb0AdvancePortResets();
    EmuUsb0UpdateRhscSource();
    EmuUsb0RunTransferEngine(true);
    if(!EmuUsb0InterruptPending())
        return;

    // On the single Xbox CPU the HID driver cannot start another transfer
    // while its ISR is reclaiming TDs with master interrupts masked. Keep
    // foreground MMIO out of that interval. The ISR re-enters on this thread.
    if(!cxbx::usb::HidEnabled())
        lock.unlock();
    service();
}
bool EmuUsb0IsMmioAddress(std::uint32_t Address)
{
    return Address >= EmuUsb0MmioBase && Address <= EmuUsb0MmioEnd;
}

static std::uint32_t EmuUsb0Offset(std::uint32_t Address)
{
    return Address - EmuUsb0MmioBase;
}

// The controller owns its latches. Other devices cannot evict them from
// the runtime's generic MMIO register cache.
static std::uint32_t g_Registers[1024]{};
static std::uint32_t& EmuUsb0CachedRegister(std::uint32_t address)
{
    return g_Registers[EmuUsb0Offset(address) / 4];
}

static bool EmuUsb0IsPortStatus(std::uint32_t Offset, std::uint32_t* PortIndex)
{
    if(Offset < EmuUsbHcRhPortStatus0 ||
       Offset >= EmuUsbHcRhPortStatus0 + EmuUsbPortCount * 4 || (Offset & 3u) != 0)
        return false;
    *PortIndex = (Offset - EmuUsbHcRhPortStatus0) / 4;
    return true;
}

// ---------------------------------------------------------------------------
// The synthetic controller handles control and interrupt transfers with
// contiguous guest buffers. Isochronous endpoints and disjoint page pairs
// are outside the current model.

static const std::uint32_t EmuUsbEdSkip = 1u << 14u;
static const std::uint32_t EmuUsbEdIsochronous = 1u << 15u;
static const std::uint32_t EmuUsbEdHeadHalted = 1u << 0u;
static const std::uint32_t EmuUsbEdHeadToggleCarry = 1u << 1u;
static const std::uint32_t EmuUsbTdCcNoError = 0;
static const std::uint32_t EmuUsbTdCcStall = 4;

static bool EmuUsb0ReadGuestDword(std::uint32_t Physical, std::uint32_t* Value)
{
    return EmuUsb0ReadGuest(Physical, Value, sizeof(*Value));
}

static bool EmuUsb0WriteGuestDword(std::uint32_t Physical, std::uint32_t Value)
{
    return EmuUsb0WriteGuest(Physical, &Value, sizeof(Value));
}

// The stub device: an original Xbox "Duke" gamepad. XID gamepads are
// vendor-specific (interface class 0x58, subclass 0x42), full-speed, with an
// interrupt IN (0x81) and interrupt OUT (0x02) endpoint of 32 bytes each.
static const std::uint8_t g_EmuUsb0DeviceDescriptor[18] = {
    0x12, 0x01, 0x10, 0x01, 0x00, 0x00, 0x00, 0x08, // USB 1.10, MPS0 = 8
    0x5E, 0x04, 0x02, 0x02, 0x00, 0x01, 0x00, 0x00, // 045E:0202 (Duke)
    0x00, 0x01
};
static const std::uint8_t g_EmuUsb0ConfigDescriptor[32] = {
    0x09, 0x02, 0x20, 0x00, 0x01, 0x01, 0x00, 0x80, 0x32, // config, 32 bytes total
    0x09, 0x04, 0x00, 0x00, 0x02, 0x58, 0x42, 0x00, 0x00, // interface: XID gamepad
    0x07, 0x05, 0x81, 0x03, 0x20, 0x00, 0x04,             // interrupt IN, 32 bytes
    0x07, 0x05, 0x02, 0x03, 0x20, 0x00, 0x04              // interrupt OUT, 32 bytes
};
// XID descriptor (vendor GET_DESCRIPTOR 0xC1/0x06, wValue 0x4200): bcdXid 1.00,
// bType 1 (game controller), bSubType 1 (Duke), 20-byte input / 6-byte output
// reports, no alternate product ids.
static const std::uint8_t g_EmuUsb0XidDescriptor[16] = {
    0x10, 0x42, 0x00, 0x01, 0x01, 0x01, 0x14, 0x06,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

static std::uint32_t ReadGamepad(std::uint32_t port, std::uint8_t (&report)[EmuXidInputReportSize])
{
    EmuXidGetInputReport(port, report);
    if(!cxbx::usb::HidEnabled())
        return EmuXidInputReportSize;
    const auto hid = cxbx::usb::HidInput(report);
    std::memcpy(report, hid.data(), hid.size());
    return static_cast<std::uint32_t>(hid.size());
}

struct EmuUsb0StubDeviceState
{
    std::uint8_t Address{};
    std::uint8_t Configuration{};
    cxbx::usb::HidIdle idle;
};
static EmuUsb0StubDeviceState g_EmuUsb0StubDevices[EmuUsbPortCount];

// In-flight control-transfer state, one slot per endpoint descriptor. A SETUP
// stage parks the request and its precomputed response here; the following
// data/status TDs on the same ED consume it.
struct EmuUsb0ControlSlot
{
    std::uint32_t EdPhys;
    bool Active;
    bool Stalled;
    bool outputPending;
    std::uint8_t Setup[8];
    std::uint8_t Response[64];
    std::uint32_t ResponseLength;
    std::uint32_t ResponseOffset;
};
static EmuUsb0ControlSlot g_EmuUsb0ControlSlots[8];

static EmuUsb0ControlSlot* EmuUsb0SlotForEd(std::uint32_t EdPhys)
{
    for(std::uint32_t i = 0; i < sizeof(g_EmuUsb0ControlSlots) / sizeof(g_EmuUsb0ControlSlots[0]); ++i)
    {
        if(g_EmuUsb0ControlSlots[i].Active && g_EmuUsb0ControlSlots[i].EdPhys == EdPhys)
        {
            return &g_EmuUsb0ControlSlots[i];
        }
    }
    for(std::uint32_t i = 0; i < sizeof(g_EmuUsb0ControlSlots) / sizeof(g_EmuUsb0ControlSlots[0]); ++i)
    {
        if(!g_EmuUsb0ControlSlots[i].Active)
        {
            memset(&g_EmuUsb0ControlSlots[i], 0, sizeof(g_EmuUsb0ControlSlots[i]));
            g_EmuUsb0ControlSlots[i].EdPhys = EdPhys;
            return &g_EmuUsb0ControlSlots[i];
        }
    }

    // All slots busy (should not happen with one device): recycle the first.
    memset(&g_EmuUsb0ControlSlots[0], 0, sizeof(g_EmuUsb0ControlSlots[0]));
    g_EmuUsb0ControlSlots[0].EdPhys = EdPhys;
    return &g_EmuUsb0ControlSlots[0];
}

// Match an ED's function address to a stub device. Address 0 (the default
// address, used before SET_ADDRESS completes) routes to the first device still
// unaddressed, falling back to the first device.
static EmuUsb0StubDeviceState* EmuUsb0StubDeviceForFunction(std::uint32_t FunctionAddress)
{
    const int Ports = EmuUsb0ConfiguredConnectPorts();

    if(FunctionAddress != 0)
    {
        for(int Port = 0; Port < Ports; ++Port)
        {
            if(g_EmuUsb0StubDevices[Port].Address == FunctionAddress)
            {
                return &g_EmuUsb0StubDevices[Port];
            }
        }
        return NULL;
    }

    for(int Port = 0; Port < Ports; ++Port)
    {
        if(g_EmuUsb0StubDevices[Port].Address == 0)
        {
            return &g_EmuUsb0StubDevices[Port];
        }
    }
    return Ports > 0 ? &g_EmuUsb0StubDevices[0] : NULL;
}

static void EmuUsb0SlotSetResponse(EmuUsb0ControlSlot* Slot, const std::uint8_t* Data,
                                   std::uint32_t Length, std::uint32_t RequestedLength)
{
    if(Length > RequestedLength)
    {
        Length = RequestedLength;
    }
    if(Length > sizeof(Slot->Response))
    {
        Length = sizeof(Slot->Response);
    }
    if(Data != NULL && Length != 0)
    {
        memcpy(Slot->Response, Data, Length);
    }
    Slot->ResponseLength = Length;
    Slot->ResponseOffset = 0;
}

// Service a SETUP packet against the stub gamepad. Returns false to stall the
// transfer's remaining stages (the reply real hardware gives to a request it
// does not implement).
static bool EmuUsb0StubHandleSetup(EmuUsb0ControlSlot* Slot, std::uint32_t FunctionAddress)
{
    const std::uint8_t RequestType = Slot->Setup[0];
    const std::uint8_t Request = Slot->Setup[1];
    const std::uint32_t ValueW = Slot->Setup[2] | ((std::uint32_t)Slot->Setup[3] << 8u);
    const std::uint32_t LengthW = Slot->Setup[6] | ((std::uint32_t)Slot->Setup[7] << 8u);

    Slot->ResponseLength = 0;
    Slot->ResponseOffset = 0;
    Slot->outputPending = false;

    EmuUsb0StubDeviceState* Device = EmuUsb0StubDeviceForFunction(FunctionAddress);
    if(Device == NULL)
    {
        return false;
    }

    if(cxbx::usb::HidEnabled())
    {
        if(RequestType == 0xA1 && Request == 1 && ValueW != 0x0100)
            return false; // Only the unnumbered input report exists.
        if(RequestType == 0x80 && Request == 6)
        {
            if(ValueW == 0x0100)
                EmuUsb0SlotSetResponse(Slot, cxbx::usb::HidDevice, sizeof(cxbx::usb::HidDevice), LengthW);
            else if(ValueW == 0x0200)
                EmuUsb0SlotSetResponse(Slot, cxbx::usb::HidConfiguration, sizeof(cxbx::usb::HidConfiguration), LengthW);
            else
                return false;
            return true;
        }
        if(RequestType == 0x81 && Request == 6 && ValueW == 0x2200)
        {
            EmuUsb0SlotSetResponse(Slot, cxbx::usb::HidReportDescriptor, sizeof(cxbx::usb::HidReportDescriptor), LengthW);
            return true;
        }
        if(RequestType == 0x81 && Request == 6 && ValueW == 0x2100)
        {
            EmuUsb0SlotSetResponse(Slot, cxbx::usb::HidConfiguration + 18, 9, LengthW);
            return true;
        }
        const bool gamepadInterface = Slot->Setup[4] == 0 && Slot->Setup[5] == 0;
        if(RequestType == 0x21 && Request == 10) // SET_IDLE
        {
            if(!gamepadInterface || (ValueW & 0xFFu) != 0 || LengthW != 0)
                return false;
            Device->idle.rate = static_cast<std::uint8_t>(ValueW >> 8u);
            return true;
        }
        if(RequestType == 0xA1 && Request == 2) // GET_IDLE
        {
            if(!gamepadInterface || ValueW != 0 || LengthW != 1)
                return false;
            EmuUsb0SlotSetResponse(Slot, &Device->idle.rate, 1, LengthW);
            return true;
        }
        if(RequestType == 0xC1)
            return false;
    }

    if(RequestType == 0x80 && Request == 6) // GET_DESCRIPTOR
    {
        const std::uint32_t DescriptorType = ValueW >> 8u;
        if(DescriptorType == 1)
        {
            EmuUsb0SlotSetResponse(Slot, g_EmuUsb0DeviceDescriptor,
                                   sizeof(g_EmuUsb0DeviceDescriptor), LengthW);
            return true;
        }
        if(DescriptorType == 2)
        {
            EmuUsb0SlotSetResponse(Slot, g_EmuUsb0ConfigDescriptor,
                                   sizeof(g_EmuUsb0ConfigDescriptor), LengthW);
            return true;
        }
        return false; // strings etc. -- none advertised
    }

    if(RequestType == 0x00 && Request == 5) // SET_ADDRESS
    {
        Device->Address = (std::uint8_t)(ValueW & 0x7Fu);
        return true;
    }

    if(RequestType == 0x00 && Request == 9) // SET_CONFIGURATION
    {
        Device->Configuration = (std::uint8_t)(ValueW & 0xFFu);
        Device->idle = {};
        return true;
    }

    if(RequestType == 0x80 && Request == 8) // GET_CONFIGURATION
    {
        EmuUsb0SlotSetResponse(Slot, &Device->Configuration, 1, LengthW);
        return true;
    }

    if((RequestType == 0x80 || RequestType == 0x81 || RequestType == 0x82) &&
       Request == 0) // GET_STATUS (device/interface/endpoint)
    {
        static const std::uint8_t Status[2] = { 0x00, 0x00 };
        EmuUsb0SlotSetResponse(Slot, Status, sizeof(Status), LengthW);
        return true;
    }

    if((RequestType == 0x00 || RequestType == 0x01 || RequestType == 0x02) &&
       (Request == 1 || Request == 3)) // CLEAR_FEATURE / SET_FEATURE
    {
        return true;
    }

    if(RequestType == 0x01 && Request == 11) // SET_INTERFACE
    {
        return true;
    }

    if(RequestType == 0x81 && Request == 10) // GET_INTERFACE
    {
        static const std::uint8_t AltSetting = 0x00;
        EmuUsb0SlotSetResponse(Slot, &AltSetting, 1, LengthW);
        return true;
    }

    if(RequestType == 0xC1 && Request == 6 && ValueW == 0x4200) // XID descriptor
    {
        EmuUsb0SlotSetResponse(Slot, g_EmuUsb0XidDescriptor,
                               sizeof(g_EmuUsb0XidDescriptor), LengthW);
        return true;
    }

    if(RequestType == 0xC1 && Request == 1) // XID GET_CAPABILITIES
    {
        std::uint8_t Capabilities[20];
        memset(Capabilities, 0xFF, sizeof(Capabilities));
        Capabilities[0] = 0x00;
        if((ValueW >> 8u) == 1) // input capabilities: 20-byte report
        {
            Capabilities[1] = 0x14;
            EmuUsb0SlotSetResponse(Slot, Capabilities, 20, LengthW);
            return true;
        }
        if((ValueW >> 8u) == 2) // output capabilities: 6-byte report
        {
            Capabilities[1] = 0x06;
            EmuUsb0SlotSetResponse(Slot, Capabilities, 6, LengthW);
            return true;
        }
        return false;
    }

    if(RequestType == 0xA1 && Request == 1 && (ValueW >> 8u) == 1) // GET_REPORT
    {
        // Use the same input snapshot and encoding as interrupt IN.
        std::uint8_t Report[EmuXidInputReportSize] = { 0 };
        const std::uint32_t length = ReadGamepad(static_cast<std::uint32_t>(Device - g_EmuUsb0StubDevices), Report);
        EmuUsb0SlotSetResponse(Slot, Report, length, LengthW);
        return true;
    }

    if(!cxbx::usb::HidEnabled() && RequestType == 0x21 && Request == 9) // XID SET_REPORT
    {
        Slot->outputPending = ValueW == 0x0200 && LengthW == EmuXidOutputReportSize &&
                              !Slot->Setup[4] && !Slot->Setup[5];
        return Slot->outputPending;
    }

    return false;
}

static std::uint32_t g_EmuUsb0DoneQueueHead = 0;
// Only accessed under controllerMutex, including recursive MMIO.
static bool g_EmuUsb0EngineBusy = false;

void EmuUsb0Reset()
{
    const std::lock_guard lock(controllerMutex);
    for(unsigned long port = 0; port < EmuUsbPortCount; ++port)
    {
        EmuXidStopOutput(port);
    }
    std::fill_n(g_Registers, 1024, 0);
    std::fill_n(g_EmuUsb0PortStatus, EmuUsbPortCount, 0);
    std::fill_n(g_EmuUsb0PortResetTicks, EmuUsbPortCount, 0);
    std::fill_n(g_EmuUsb0StubDevices, EmuUsbPortCount, EmuUsb0StubDeviceState{});
    std::fill_n(g_EmuUsb0ControlSlots, 8, EmuUsb0ControlSlot{});
    g_EmuUsb0IntStatus = 0;
    g_EmuUsb0IntEnable = 0;
    g_EmuUsb0FmNumber = 0;
    g_EmuUsb0DoneQueueHead = 0;
}

// Opt-in engine trace (CXBX_USB_TD_TRACE=1): reports what the list walk
// actually sees -- list heads, each ED's raw dwords and the resolved host
// address -- so a driver whose transfers never retire can be triaged from the
// run log. State-change gated, so the 125 Hz idle walk stays quiet.
static bool EmuUsb0TdTraceEnabled(void)
{
    static const bool enabled = []
    {
        char value[2]{};
        return cxbx::platform::ReadEnvironment("CXBX_USB_TD_TRACE", value) != 0;
    }();
    return enabled;
}

// Retire one TD: write back its condition code and buffer pointer, push it on
// the done queue (NextTD becomes the done-queue link, as on hardware), and
// advance the ED's head past it -- halting the endpoint on error. Quiet
// suppresses the per-TD log line: periodic interrupt endpoints retire a TD
// every few frames forever, unlike the finite enumeration traffic.
static void EmuUsb0RetireTd(std::uint32_t EdPhys, std::uint32_t TdPhys, std::uint32_t TdControl,
                            std::uint32_t NewBufferPointer, std::uint32_t ConditionCode,
                            bool HaltEndpoint, bool Quiet = false)
{
    std::uint32_t NextTd = 0;
    static_cast<void>(EmuUsb0ReadGuestDword(TdPhys + 8, &NextTd));

    std::uint32_t HeadP = 0;
    static_cast<void>(EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP));

    // Preserve the transfer fields, clear the error count, set the condition.
    const std::uint32_t UpdatedControl = (TdControl & 0x03FFFFFFu) | (ConditionCode << 28u);
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 0, UpdatedControl));
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 4, NewBufferPointer));
    static_cast<void>(EmuUsb0WriteGuestDword(TdPhys + 8, g_EmuUsb0DoneQueueHead));
    g_EmuUsb0DoneQueueHead = TdPhys;

    std::uint32_t NewHead = (NextTd & ~0xFu) | (HeadP & EmuUsbEdHeadToggleCarry);
    if(HaltEndpoint)
    {
        NewHead |= EmuUsbEdHeadHalted;
    }
    static_cast<void>(EmuUsb0WriteGuestDword(EdPhys + 8, NewHead));

    if(!Quiet)
    {
        std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TD 0x%.08X retired cc=%u%s.\n",
                     UsbThreadId(), TdPhys, ConditionCode,
                     HaltEndpoint ? " (endpoint halted)" : "");
        std::fflush(UsbTraceStream());
    }
}

static bool DeliverXidOutput(const EmuUsb0StubDeviceState* device, std::uint32_t address, std::uint32_t length)
{
    std::uint8_t report[EmuXidOutputReportSize]{};
    return device && length == sizeof(report) && EmuUsb0ReadGuest(address, report, length) &&
           EmuXidQueueOutput(static_cast<unsigned long>(device - g_EmuUsb0StubDevices), report, length);
}

// Service a non-control endpoint of the stub gamepad. Interrupt IN (0x81)
// completes one queued TD per visit with the latest gamepad report.
// The periodic list controls the HID cadence. XID OUT (0x02, rumble)
// TDs update the desired motor state. The direction comes from the
// ED's D field (01 OUT / 10 IN); the 00/11 "get from TD" encodings fall back
// to the TD's DP bits. Data toggles are not modeled: nothing in this engine
// consumes them, and the guest driver only ever sees the carry bit it wrote.
static void EmuUsb0ProcessInterruptEndpoint(std::uint32_t EdPhys, std::uint32_t EdControl,
                                            std::uint32_t TailP)
{
    const std::uint32_t FunctionAddress = EdControl & 0x7Fu;
    EmuUsb0StubDeviceState* Device = EmuUsb0StubDeviceForFunction(FunctionAddress);
    if(Device == NULL)
    {
        return; // no stub device at this address: TDs stay pending (a NAK)
    }

    std::uint32_t HeadP = 0;
    if(!EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP) ||
       (HeadP & EmuUsbEdHeadHalted) != 0)
    {
        return;
    }

    const std::uint32_t TdPhys = HeadP & ~0xFu;
    if(TdPhys == 0 || TdPhys == (TailP & ~0xFu))
    {
        return; // queue empty
    }

    std::uint32_t Td[4];
    if(!EmuUsb0ReadGuest(TdPhys, Td, sizeof(Td)))
    {
        return;
    }

    std::uint32_t Direction = (EdControl >> 11u) & 3u;
    if(Direction != 1 && Direction != 2)
    {
        Direction = (Td[0] >> 19u) & 3u;
    }

    const std::uint32_t Cbp = Td[1];
    const std::uint32_t BufferEnd = Td[3];
    const std::uint32_t BufferLength =
        (Cbp != 0 && BufferEnd >= Cbp) ? BufferEnd - Cbp + 1 : 0;
    const bool Quiet = !EmuUsb0TdTraceEnabled();

    const bool hid = cxbx::usb::HidEnabled();
    if(!cxbx::usb::GamepadEndpoint(hid, (EdControl >> 7u) & 0xFu, Direction))
    {
        EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
        return;
    }

    if(Direction == 2) // interrupt IN: deliver a gamepad report
    {
        std::uint8_t Report[EmuXidInputReportSize] = { 0 };
        const std::uint32_t length = ReadGamepad(static_cast<std::uint32_t>(Device - g_EmuUsb0StubDevices), Report);

        const auto frame = static_cast<std::uint16_t>(g_EmuUsb0FmNumber);
        cxbx::usb::HidReport input{};
        if(hid)
        {
            std::memcpy(input.data(), Report, input.size());
            if(!Device->idle.Due(input, frame))
                return;
        }

        const std::uint32_t Copy =
            BufferLength < length ? BufferLength : length;
        if(Copy != 0 && !EmuUsb0WriteGuest(Cbp, Report, Copy))
        {
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
            return;
        }

        if(hid && Copy == length)
            Device->idle.Delivered(input, frame);

        if(!Quiet)
        {
            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TDT intr-IN ep 0x%X report "
                                           "btn=%.02X%.02X copy=%u -> TD 0x%.08X.\n",
                         UsbThreadId(), (EdControl >> 7u) & 0xFu, Report[3],
                         Report[2], Copy, TdPhys);
            std::fflush(UsbTraceStream());
        }

        const std::uint32_t NewCbp = (Copy == BufferLength) ? 0 : Cbp + Copy;
        EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], NewCbp, EmuUsbTdCcNoError, false,
                        Quiet);
        return;
    }

    if(!DeliverXidOutput(Device, Cbp, BufferLength))
    {
        EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true, Quiet);
        return;
    }
    EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false, Quiet);
}

// Service every ready TD queued on one endpoint descriptor.
static void EmuUsb0ProcessEndpoint(std::uint32_t EdPhys)
{
    std::uint32_t EdControl = 0;
    std::uint32_t TailP = 0;
    if(!EmuUsb0ReadGuestDword(EdPhys + 0, &EdControl) ||
       !EmuUsb0ReadGuestDword(EdPhys + 4, &TailP))
    {
        if(EmuUsb0TdTraceEnabled())
        {
            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TDT ED 0x%.08X unreadable (host 0x%.08X).\n",
                         UsbThreadId(), EdPhys, EmuUsb0HostFromPhysical(EdPhys));
            std::fflush(UsbTraceStream());
        }
        return;
    }

    if(EmuUsb0TdTraceEnabled())
    {
        std::uint32_t HeadNow = 0;
        static_cast<void>(EmuUsb0ReadGuestDword(EdPhys + 8, &HeadNow));
        static std::uint32_t s_LastReported[8][4];
        const std::uint32_t Slot = (EdPhys >> 4u) & 7u;
        if(s_LastReported[Slot][0] != EdPhys || s_LastReported[Slot][1] != EdControl ||
           s_LastReported[Slot][2] != TailP || s_LastReported[Slot][3] != HeadNow)
        {
            s_LastReported[Slot][0] = EdPhys;
            s_LastReported[Slot][1] = EdControl;
            s_LastReported[Slot][2] = TailP;
            s_LastReported[Slot][3] = HeadNow;
            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TDT ED 0x%.08X (host 0x%.08X) ctrl=0x%.08X "
                                           "tail=0x%.08X head=0x%.08X.\n",
                         UsbThreadId(), EdPhys, EmuUsb0HostFromPhysical(EdPhys),
                         EdControl, TailP, HeadNow);
            std::fflush(UsbTraceStream());
        }
    }

    if((EdControl & (EmuUsbEdSkip | EmuUsbEdIsochronous)) != 0)
    {
        return;
    }

    const std::uint32_t FunctionAddress = EdControl & 0x7Fu;
    const std::uint32_t EndpointNumber = (EdControl >> 7u) & 0xFu;
    if(EndpointNumber != 0)
    {
        EmuUsb0ProcessInterruptEndpoint(EdPhys, EdControl, TailP);
        return;
    }

    for(std::uint32_t Processed = 0; Processed < 32; ++Processed)
    {
        std::uint32_t HeadP = 0;
        if(!EmuUsb0ReadGuestDword(EdPhys + 8, &HeadP))
        {
            return;
        }
        if((HeadP & EmuUsbEdHeadHalted) != 0)
        {
            return;
        }

        const std::uint32_t TdPhys = HeadP & ~0xFu;
        if(TdPhys == 0 || TdPhys == (TailP & ~0xFu))
        {
            return; // queue empty
        }

        std::uint32_t Td[4];
        if(!EmuUsb0ReadGuest(TdPhys, Td, sizeof(Td)))
        {
            return;
        }

        const std::uint32_t Direction = (Td[0] >> 19u) & 3u; // 0=SETUP, 1=OUT, 2=IN
        const std::uint32_t Cbp = Td[1];
        const std::uint32_t BufferEnd = Td[3];
        const std::uint32_t BufferLength =
            (Cbp != 0 && BufferEnd >= Cbp) ? BufferEnd - Cbp + 1 : 0;

        EmuUsb0ControlSlot* Slot = EmuUsb0SlotForEd(EdPhys);

        if(Direction == 0) // SETUP stage
        {
            if(BufferLength < 8 || !EmuUsb0ReadGuest(Cbp, Slot->Setup, 8))
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            Slot->Active = true;
            Slot->Stalled = !EmuUsb0StubHandleSetup(Slot, FunctionAddress);

            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 SETUP fa=%u bmReq=0x%.02X bReq=0x%.02X "
                                           "wValue=0x%.04X wLength=%u -> %s.\n",
                         UsbThreadId(), FunctionAddress, Slot->Setup[0],
                         Slot->Setup[1],
                         (std::uint32_t)(Slot->Setup[2] | ((std::uint32_t)Slot->Setup[3] << 8u)),
                         (std::uint32_t)(Slot->Setup[6] | ((std::uint32_t)Slot->Setup[7] << 8u)),
                         Slot->Stalled ? "STALL" : "ok");
            std::fflush(UsbTraceStream());

            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false);
        }
        else if(Direction == 2) // IN: data stage or status of an OUT/no-data request
        {
            if(Slot->Stalled || Slot->outputPending)
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            std::uint32_t Remaining = 0;
            if(Slot->Active && Slot->ResponseLength > Slot->ResponseOffset)
            {
                Remaining = Slot->ResponseLength - Slot->ResponseOffset;
            }
            std::uint32_t Copy = Remaining < BufferLength ? Remaining : BufferLength;
            if(EmuUsb0TdTraceEnabled() && Copy != 0)
            {
                std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TDT IN data phys 0x%.08X -> host 0x%.08X "
                                               "copy=%u first=%.02X%.02X.\n",
                             UsbThreadId(), Cbp, EmuUsb0HostFromPhysical(Cbp), Copy,
                             Slot->Response[Slot->ResponseOffset],
                             Copy > 1 ? Slot->Response[Slot->ResponseOffset + 1] : 0);
                std::fflush(UsbTraceStream());
            }
            if(Copy != 0 &&
               !EmuUsb0WriteGuest(Cbp, Slot->Response + Slot->ResponseOffset, Copy))
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }
            Slot->ResponseOffset += Copy;

            if(BufferLength == 0)
            {
                Slot->Active = false; // zero-length status stage completes the transfer
            }

            // Fully-filled buffer reads back CBP=0; a short packet leaves CBP
            // just past the last byte written (lenient: short IN completes
            // NoError regardless of the TD's bufferRounding bit).
            const std::uint32_t NewCbp = (Copy == BufferLength) ? 0 : Cbp + Copy;
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], NewCbp, EmuUsbTdCcNoError, false);
        }
        else if(Direction == 1) // OUT: data stage or status of an IN request
        {
            if(Slot->Stalled)
            {
                EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                continue;
            }

            if(Slot->outputPending)
            {
                Slot->outputPending = false;
                if(!DeliverXidOutput(EmuUsb0StubDeviceForFunction(FunctionAddress), Cbp, BufferLength))
                {
                    Slot->Stalled = true;
                    EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
                    continue;
                }
            }
            if(BufferLength == 0)
            {
                Slot->Active = false; // status stage completes the transfer
            }
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], 0, EmuUsbTdCcNoError, false);
        }
        else // reserved direction encoding
        {
            EmuUsb0RetireTd(EdPhys, TdPhys, Td[0], Cbp, EmuUsbTdCcStall, true);
        }
    }
}

static void EmuUsb0ProcessEndpointList(std::uint32_t HeadRegisterOffset)
{
    std::uint32_t EdPhys =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + HeadRegisterOffset) & ~0xFu;

    if(EmuUsb0TdTraceEnabled())
    {
        static std::uint32_t s_LastHead[2] = { 0xFFFFFFFF, 0xFFFFFFFF };
        const std::uint32_t Index = HeadRegisterOffset == EmuUsbHcControlHeadEd ? 0 : 1;
        if(s_LastHead[Index] != EdPhys)
        {
            s_LastHead[Index] = EdPhys;
            std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 TDT %s list head now 0x%.08X.\n",
                         UsbThreadId(),
                         Index == 0 ? "control" : "bulk", EdPhys);
            std::fflush(UsbTraceStream());
        }
    }

    for(std::uint32_t Count = 0; Count < 32 && EdPhys != 0; ++Count)
    {
        EmuUsb0ProcessEndpoint(EdPhys);

        std::uint32_t NextEd = 0;
        if(!EmuUsb0ReadGuestDword(EdPhys + 12, &NextEd))
        {
            return;
        }
        EdPhys = NextEd & ~0xFu;
    }
}

// Walk the periodic schedule: the HCCA opens with 32 interrupt-ED list heads,
// one per frame slot. Drivers build a polling tree where several slots share
// ED chains (a 4 ms endpoint appears in 8 of the 32), so each pass dedups on
// the ED address -- otherwise one pass would service the same endpoint many
// times over and flood it with duplicate reports. Chains converge: once an
// already-visited ED shows up, the rest of that chain was walked too.
static void EmuUsb0ProcessPeriodicLists(std::uint32_t Hcca)
{
    std::uint32_t Visited[64];
    std::uint32_t VisitedCount = 0;

    for(std::uint32_t Entry = 0; Entry < 32; ++Entry)
    {
        std::uint32_t EdPhys = 0;
        if(!EmuUsb0ReadGuestDword(Hcca + Entry * 4, &EdPhys))
        {
            continue;
        }
        EdPhys &= ~0xFu;

        for(std::uint32_t Count = 0; Count < 32 && EdPhys != 0; ++Count)
        {
            bool AlreadyVisited = false;
            for(std::uint32_t i = 0; i < VisitedCount; ++i)
            {
                if(Visited[i] == EdPhys)
                {
                    AlreadyVisited = true;
                    break;
                }
            }
            if(AlreadyVisited)
            {
                break;
            }
            if(VisitedCount < sizeof(Visited) / sizeof(Visited[0]))
            {
                Visited[VisitedCount++] = EdPhys;
            }

            EmuUsb0ProcessEndpoint(EdPhys);

            std::uint32_t NextEd = 0;
            if(!EmuUsb0ReadGuestDword(EdPhys + 12, &NextEd))
            {
                break;
            }
            EdPhys = NextEd & ~0xFu;
        }
    }
}

// Publish accumulated retired TDs: hardware only writes a new HccaDoneHead
// once the driver has acknowledged the previous one by clearing WDH.
static void EmuUsb0FlushDoneQueue(void)
{
    if(g_EmuUsb0DoneQueueHead == 0 ||
       (g_EmuUsb0IntStatus & EmuUsbIntStatusWDH) != 0)
    {
        return;
    }

    const std::uint32_t Hcca =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcHcca) & ~0xFFu;
    if(Hcca == 0)
    {
        return;
    }

    if(!EmuUsb0WriteGuestDword(Hcca + EmuUsbHccaDoneHeadOffset,
                               g_EmuUsb0DoneQueueHead))
    {
        return;
    }

    // Enumeration produces a handful of these; a live interrupt endpoint
    // produces one per pass forever. Log the first stretch, then go quiet
    // unless the TD trace is on.
    static int s_LoggedFlushes = 0;
    if(s_LoggedFlushes < 64 || EmuUsb0TdTraceEnabled())
    {
        ++s_LoggedFlushes;
        std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 done head 0x%.08X -> HCCA, WDH raised.\n",
                     UsbThreadId(), g_EmuUsb0DoneQueueHead);
        std::fflush(UsbTraceStream());
    }

    g_EmuUsb0DoneQueueHead = 0;
    g_EmuUsb0IntStatus |= EmuUsbIntStatusWDH;
}

static void EmuUsb0ProcessEndpointListAt(std::uint32_t slot)
{
    std::uint32_t address = 0;
    for(unsigned i = 0; i < 32 && EmuUsb0ReadGuestDword(slot, &address); ++i)
    {
        address &= ~0xFu;
        if(!address)
            break;
        EmuUsb0ProcessEndpoint(address);
        slot = address + 12;
    }
}

static void EmuUsb0RunTransferEngine(bool tick)
{
    if(EmuUsb0ConfiguredConnectPorts() <= 0)
    {
        return;
    }

    const std::uint32_t Control =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcControl);
    if((Control & EmuUsbHcControlHcfsMask) != EmuUsbHcControlHcfsOperational)
    {
        return;
    }

    // Do not retire a TD twice on an MMIO re-entry.
    if(std::exchange(g_EmuUsb0EngineBusy, true))
    {
        return;
    }

    // The delivery thread refreshes injected reports at the SOF cadence; when
    // it is not running (CXBX_USB_IRQ off) the guest's own MMIO polls are the
    // only tick, so a polling XID driver would read a neutral gamepad forever.
    // The injected refresh never calls the host backend and is MMIO-safe.
    EmuXidRefreshInjectedReports(EmuUsb0ConfiguredConnectPorts());

    // Mirror the frame number into the HCCA like the hardware's per-frame write.
    const std::uint32_t Hcca =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcHcca) & ~0xFFu;
    if(Hcca != 0)
    {
        static_cast<void>(EmuUsb0WriteGuestDword(
            Hcca + EmuUsbHccaFrameNumberOffset, g_EmuUsb0FmNumber & 0xFFFFu));
    }

    if((Control & EmuUsbHcControlCle) != 0)
    {
        EmuUsb0ProcessEndpointList(EmuUsbHcControlHeadEd);
    }
    if((Control & EmuUsbHcControlBle) != 0)
    {
        EmuUsb0ProcessEndpointList(EmuUsbHcBulkHeadEd);
    }
    if((Control & EmuUsbHcControlPle) != 0 && Hcca != 0)
    {
        // An ISR acknowledges a completion through MMIO. Servicing a
        // freshly requeued interrupt TD on that read starves the guest's
        // unbind path. HID polls only the current frame's periodic list.
        if(!cxbx::usb::HidEnabled())
            EmuUsb0ProcessPeriodicLists(Hcca);
        else if(tick)
            EmuUsb0ProcessEndpointListAt(Hcca + (g_EmuUsb0FmNumber & 31u) * 4);
    }

    // The lists were serviced; consume the list-filled bits like hardware does.
    const std::uint32_t CommandStatus =
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcCommandStatus);
    if((CommandStatus & (EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf)) != 0)
    {
        EmuUsb0CachedRegister(EmuUsb0MmioBase + EmuUsbHcCommandStatus) = CommandStatus & ~(EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf);
    }

    EmuUsb0FlushDoneQueue();

    g_EmuUsb0EngineBusy = false;
}

std::uint32_t EmuUsb0ReadRegister32(std::uint32_t Address)
{
    const std::lock_guard lock(controllerMutex);
    std::uint32_t Offset = EmuUsb0Offset(Address);
    std::uint32_t PortIndex = 0;
    std::uint32_t Value;

    // A polling driver must see the synthetic connect too, not only one that
    // enables the interrupt delivery thread. Likewise its port resets and
    // queued transfers must make progress even without the delivery thread.
    EmuUsb0MaybeSyntheticConnect();
    EmuUsb0AdvancePortResets();
    EmuUsb0UpdateRhscSource();
    EmuUsb0RunTransferEngine();

    if(Offset == 0)
    {
        Value = EmuUsbOhciRevision;
    }
    else if(EmuUsb0IsPortStatus(Offset, &PortIndex))
    {
        Value = g_EmuUsb0PortStatus[PortIndex];
    }
    else if(Offset == EmuUsbHcRhDescriptorA)
    {
        // Keep whatever the driver wrote back (it read-modify-writes this
        // register during init) but always report the real port count.
        Value = EmuUsb0CachedRegister(Address);
        Value &= ~EmuUsbRhDescriptorANdpMask;
        Value |= EmuUsbPortCount | EmuUsbRhDescriptorANps | EmuUsbRhDescriptorANocp;
    }
    else if(Offset == EmuUsbHcCommandStatus)
    {
        // The controller reset bit self-clears once the reset completes.
        Value = EmuUsb0CachedRegister(Address) & ~EmuUsbHcCommandStatusReset;
    }
    else if(Offset == EmuUsbHcInterruptStatus)
    {
        Value = g_EmuUsb0IntStatus;
    }
    else if(Offset == EmuUsbHcInterruptEnable)
    {
        Value = g_EmuUsb0IntEnable;
    }
    else if(Offset == EmuUsbHcFmNumber)
    {
        Value = g_EmuUsb0FmNumber;
    }
    else
    {
        Value = EmuUsb0CachedRegister(Address);
    }

    std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 MMIO read 0x%.08X = 0x%.08X.\n",
                 UsbThreadId(), Address, Value);
    std::fflush(UsbTraceStream());

    return Value;
}

// Apply OHCI HcRhPortStatus write semantics: set/clear enable, power and reset,
// and write-1-to-clear the change bits. With no device attached (CCS clear) the
// enable/reset writes are no-ops and the change bits simply clear, so the
// guest's "clear change, re-read" hub poll terminates.
static void EmuUsb0WritePortStatus(std::uint32_t PortIndex, std::uint32_t Value)
{
    std::uint32_t Status = g_EmuUsb0PortStatus[PortIndex];

    if(Value & (1u << 0u)) // ClearPortEnable
        Status &= ~EmuUsbPortPES;
    if((Value & (1u << 1u)) && (Status & EmuUsbPortCCS)) // SetPortEnable
        Status |= EmuUsbPortPES;
    if((Value & (1u << 4u)) && (Status & EmuUsbPortCCS)) // SetPortReset -> in progress
    {
        // Port disabled while the reset runs; EmuUsb0AdvancePortResets
        // completes it (PES + PRSC) a couple of ticks later.
        Status = (Status | EmuUsbPortPRS) & ~EmuUsbPortPES;
        g_EmuUsb0PortResetTicks[PortIndex] = 2;
        // A bus reset returns the attached device to its default state.
        EmuXidStopOutput(PortIndex);
        g_EmuUsb0StubDevices[PortIndex] = {};
    }
    if(Value & (1u << 8u)) // SetPortPower
        Status |= EmuUsbPortPPS;
    if(Value & (1u << 9u)) // ClearPortPower
        Status &= ~EmuUsbPortPPS;

    // A disabled or unpowered port must not leave the last motor command
    // running until the next report or device reset.
    if((Value & ((1u << 0u) | (1u << 9u))) &&
       (Status & (EmuUsbPortPES | EmuUsbPortPPS)) != (EmuUsbPortPES | EmuUsbPortPPS))
    {
        EmuXidStopOutput(PortIndex);
    }
    Status &= ~(Value & EmuUsbPortChangeMask); // write-1-to-clear change bits
    g_EmuUsb0PortStatus[PortIndex] = Status;
}

void EmuUsb0WriteRegister32(std::uint32_t Address, std::uint32_t Value)
{
    const std::lock_guard lock(controllerMutex);
    std::uint32_t Offset = EmuUsb0Offset(Address);
    std::uint32_t PortIndex = 0;

    if(EmuUsb0IsPortStatus(Offset, &PortIndex))
        EmuUsb0WritePortStatus(PortIndex, Value);
    else if(Offset == EmuUsbHcInterruptStatus)
        g_EmuUsb0IntStatus &= ~Value; // write-1-to-clear
    else if(Offset == EmuUsbHcInterruptEnable)
        g_EmuUsb0IntEnable |= Value; // set-bits register
    else if(Offset == EmuUsbHcInterruptDisable)
        g_EmuUsb0IntEnable &= ~Value; // paired clear-bits register
    else
        EmuUsb0CachedRegister(Address) = Value;

    // The driver announcing freshly queued work (ControlListFilled /
    // BulkListFilled) is the natural moment to service the lists.
    if(Offset == EmuUsbHcCommandStatus &&
       (Value & (EmuUsbHcCommandStatusClf | EmuUsbHcCommandStatusBlf)) != 0)
    {
        EmuUsb0RunTransferEngine();
    }

    std::fprintf(UsbTraceStream(), "Emu (0x%X): USB0 MMIO write 0x%.08X = 0x%.08X.\n",
                 UsbThreadId(), Address, Value);
    std::fflush(UsbTraceStream());
}
