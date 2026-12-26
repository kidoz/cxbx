// Builds the 20-byte XID (Xbox controller) input reports the OHCI
// transfer-descriptor engine's stub gamepad delivers on its interrupt-IN
// endpoint (and to XID GET_REPORT), from the host gamepad backend or the
// injected-state environment variables.
#include "core/xid_input_report.h"

#include "core/host_input.h"

#include <chrono>
#include <cstdlib>
#include <mutex>

#include <cstdio>
#include <cstring>

namespace
{
// XID input report layout: bReportId 0, bLength 0x14, a 16-bit little-endian
// digital-button mask, eight 8-bit analog buttons in A, B, X, Y, Black, White,
// left-trigger, right-trigger order (exactly GamepadState::analogButtons), then
// four 16-bit little-endian stick axes (LX, LY, RX, RY).
void BuildXidReport(const HostInput::GamepadState& state,
                    unsigned char report[EmuXidInputReportSize])
{
    report[0] = 0;
    report[1] = EmuXidInputReportSize;
    report[2] = static_cast<unsigned char>(state.buttons & 0xFFu);
    report[3] = static_cast<unsigned char>((state.buttons >> 8) & 0xFFu);
    for(std::size_t i = 0; i < state.analogButtons.size(); ++i)
    {
        report[4 + i] = state.analogButtons[i];
    }
    const std::int16_t axes[4] = { state.leftThumbX, state.leftThumbY,
                                   state.rightThumbX, state.rightThumbY };
    for(std::size_t i = 0; i < 4; ++i)
    {
        const std::uint16_t value = static_cast<std::uint16_t>(axes[i]);
        report[12 + i * 2] = static_cast<unsigned char>(value & 0xFFu);
        report[13 + i * 2] = static_cast<unsigned char>(value >> 8);
    }
}

enum class InjectionMode
{
    Off,
    Static,
    Sequence,
};

// Both the delivery thread and a guest MMIO poll may publish reports.
std::mutex g_ReportLock;
unsigned char g_Reports[HostInput::MaxPorts][EmuXidInputReportSize];
bool g_ReportsSeeded = false;

struct Injection
{
    InjectionMode mode = InjectionMode::Off;
    HostInput::GamepadState state{};
    HostInput::InjectedGamepadSequence sequence;
    std::chrono::steady_clock::time_point startTick{};

    Injection();
};

void SeedNeutralReportsLocked()
{
    if(g_ReportsSeeded)
    {
        return;
    }
    const HostInput::GamepadState neutral{};
    for(std::size_t port = 0; port < HostInput::MaxPorts; ++port)
    {
        BuildXidReport(neutral, g_Reports[port]);
    }
    g_ReportsSeeded = true;
}

Injection::Injection()
{
    const auto* sequenceText = std::getenv("CXBX_INPUT_STATE_SEQUENCE");
    if(sequenceText && std::strlen(sequenceText) < 16384 &&
       sequence.Parse(sequenceText))
    {
        mode = InjectionMode::Sequence;
        startTick = std::chrono::steady_clock::now();
        printf("Emu: USB XID timed input injection active (%zu frames).\n",
               sequence.Size());
        fflush(stdout);
        return;
    }

    const auto* stateText = std::getenv("CXBX_INPUT_STATE");
    if(stateText && std::strlen(stateText) < 256 &&
       HostInput::ParseInjectedGamepadState(stateText, state))
    {
        mode = InjectionMode::Static;
        printf("Emu: USB XID input injection active (wButtons=0x%04X).\n",
               state.buttons);
        fflush(stdout);
    }
}

void RefreshReports(unsigned long portCount, bool allowHostPoll)
{
    // Construct directly in static storage. No partially parsed frame list or
    // uninitialized clock is visible to a concurrent first MMIO refresh.
    static const Injection injection;
    if(injection.mode == InjectionMode::Off && !allowHostPoll)
    {
        return;
    }

    HostInput::GamepadState injected = injection.state;
    std::uint32_t connectedMask = 0;
    if(injection.mode == InjectionMode::Sequence)
    {
        const auto elapsed = std::chrono::steady_clock::now() - injection.startTick;
        injected = injection.sequence.StateAt(static_cast<std::uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
    }
    else if(injection.mode == InjectionMode::Off && HostInput::IsInitialized())
    {
        // Probing disconnected ports on every USB tick is expensive.
        connectedMask = HostInput::GetConnectionSnapshot(true, false).currentMask;
    }

    unsigned char reports[HostInput::MaxPorts][EmuXidInputReportSize];
    for(std::size_t port = 0; port < HostInput::MaxPorts; ++port)
    {
        HostInput::GamepadState state{};
        if(port < portCount)
        {
            if(injection.mode != InjectionMode::Off)
            {
                state = injected;
            }
            else if((connectedMask & (1u << port)) != 0 &&
                    !HostInput::Poll(static_cast<std::uint32_t>(port), state))
            {
                state = {};
            }
        }
        BuildXidReport(state, reports[port]);
    }

    const std::lock_guard lock(g_ReportLock);
    memcpy(g_Reports, reports, sizeof(g_Reports));
    g_ReportsSeeded = true;
}
} // namespace

extern "C" void EmuXidRefreshInputReports(unsigned long portCount)
{
    RefreshReports(portCount, true);
}

extern "C" void EmuXidRefreshInjectedReports(unsigned long portCount)
{
    RefreshReports(portCount, false);
}

extern "C" void EmuXidGetInputReport(unsigned long Port,
                                     unsigned char Report[EmuXidInputReportSize])
{
    if(Report == NULL)
    {
        return;
    }
    if(Port >= HostInput::MaxPorts)
    {
        Port = 0;
    }

    const std::lock_guard lock(g_ReportLock);
    SeedNeutralReportsLocked();
    memcpy(Report, g_Reports[Port], EmuXidInputReportSize);
}
