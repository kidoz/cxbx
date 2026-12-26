#include "core/host_input.h"
#include "../../src/cxbx/src/hle/input/input_swap_clock.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace
{
int g_failures = 0;

template <typename Actual, typename Expected>
void Check(const char* name, Actual actual, Expected expected)
{
    if(actual != expected)
    {
        std::fprintf(stderr, "FAIL %s expected=%lld actual=%lld\n", name,
                     static_cast<long long>(expected),
                     static_cast<long long>(actual));
        ++g_failures;
    }
}

constexpr std::uint16_t Button(HostInput::XInputButton button)
{
    return static_cast<std::uint16_t>(button);
}
} // namespace

static int SelectKeyboardPort(const char* number)
{
#ifdef _WIN32
    return _putenv_s("CXBX_KEYBOARD_PAD", number);
#else
    return setenv("CXBX_KEYBOARD_PAD", number, 1);
#endif
}

int main()
{
    HostInput::KeyboardPad keyboard;
    keyboard.SetKey('W', true);
    keyboard.SetKey('J', true);
    keyboard.SetKey('O', true);
    keyboard.SetKey('R', true);
    keyboard.SetKey(0x0d, true); // Enter
    keyboard.SetKey(0x20, true); // Space
    HostInput::GamepadState keyboardState{};
    HostInput::TranslateXInputGamepad(keyboard.Sample(), keyboardState);
    Check("keyboard forward", keyboardState.leftThumbY, 32767);
    Check("keyboard look left", keyboardState.rightThumbX, -32767);
    Check("keyboard start", keyboardState.buttons, 0x10);
    Check("keyboard A", keyboardState.analogButtons[0], 255);
    Check("keyboard Y", keyboardState.analogButtons[3], 255);
    Check("keyboard strike", keyboardState.analogButtons[7], 255);
    keyboard.SetKey('S', true);
    Check("keyboard opposed", keyboard.Sample().leftThumbY, 0);
    keyboard.SetKey('S', false);
    keyboard.SetKey(0x10, true); // Shift
    Check("keyboard slow movement", keyboard.Sample().leftThumbY, 16000);
    keyboard.ReleaseAll();
    Check("keyboard focus loss stick", keyboard.Sample().rightThumbX, 0);
    Check("keyboard focus loss buttons", keyboard.Sample().buttons, 0);
    Check("keyboard focus loss trigger", keyboard.Sample().rightTrigger, 0);

    HostInput::ConnectionTracker connections;
    HostInput::ConnectionSnapshot connection = connections.Snapshot();
    Check("connections initial current", connection.currentMask,
          static_cast<std::uint32_t>(0));
    Check("connections initial changed", connection.changedMask,
          static_cast<std::uint32_t>(0));

    connections.Observe(1u);
    connection = connections.Consume();
    Check("connections insertion current", connection.currentMask,
          static_cast<std::uint32_t>(1));
    Check("connections insertion changed", connection.changedMask,
          static_cast<std::uint32_t>(1));
    Check("connections insertion generation", connection.generations[0],
          static_cast<std::uint32_t>(1));

    connections.Observe(0u);
    connections.Observe(1u);
    connection = connections.Consume();
    Check("connections rapid reconnect current", connection.currentMask,
          static_cast<std::uint32_t>(1));
    Check("connections rapid reconnect latched", connection.changedMask,
          static_cast<std::uint32_t>(1));
    Check("connections rapid reconnect generation", connection.generations[0],
          static_cast<std::uint32_t>(3));

    connections.Observe(1u, 1u);
    connection = connections.Consume();
    Check("connections notified reconnect current", connection.currentMask,
          static_cast<std::uint32_t>(1));
    Check("connections notified reconnect latched", connection.changedMask,
          static_cast<std::uint32_t>(1));
    Check("connections notified reconnect generation", connection.generations[0],
          static_cast<std::uint32_t>(4));

    connections.Observe(0x0Au);
    connection = connections.Consume();
    Check("connections multi-port current", connection.currentMask,
          static_cast<std::uint32_t>(0x0A));
    Check("connections multi-port changed", connection.changedMask,
          static_cast<std::uint32_t>(0x0B));

    connections.Reset();
    connections.Observe(1u);
    connections.Consume();
    connections.Observe(0u);
    connection = connections.Consume();
    Check("fallback removal current", connection.currentMask,
          static_cast<std::uint32_t>(0));
    Check("fallback removal changed", connection.changedMask,
          static_cast<std::uint32_t>(1));
    Check("fallback removal generation", connection.generations[0],
          static_cast<std::uint32_t>(2));

    connections.Observe(1u);
    connection = connections.Consume();
    Check("fallback reinsertion current", connection.currentMask,
          static_cast<std::uint32_t>(1));
    Check("fallback reinsertion changed", connection.changedMask,
          static_cast<std::uint32_t>(1));
    Check("fallback reinsertion generation", connection.generations[0],
          static_cast<std::uint32_t>(3));

    HostInput::XInputGamepad host{};
    host.buttons = Button(HostInput::XInputButton::DPadUp) |
                   Button(HostInput::XInputButton::Start) |
                   Button(HostInput::XInputButton::LeftThumb) |
                   Button(HostInput::XInputButton::A) |
                   Button(HostInput::XInputButton::Y) |
                   Button(HostInput::XInputButton::LeftShoulder) |
                   Button(HostInput::XInputButton::RightShoulder);
    host.leftTrigger = 37;
    host.rightTrigger = 219;
    host.leftThumbX = -12345;
    host.leftThumbY = 23456;
    host.rightThumbX = 32767;
    host.rightThumbY = -32768;

    HostInput::GamepadState guest{};
    HostInput::TranslateXInputGamepad(host, guest);

    Check("digital buttons", guest.buttons, static_cast<std::uint16_t>(0x0051));
    Check("analog A", guest.analogButtons[0], static_cast<std::uint8_t>(0xFF));
    Check("analog B", guest.analogButtons[1], static_cast<std::uint8_t>(0));
    Check("analog X", guest.analogButtons[2], static_cast<std::uint8_t>(0));
    Check("analog Y", guest.analogButtons[3], static_cast<std::uint8_t>(0xFF));
    Check("black from right shoulder", guest.analogButtons[4],
          static_cast<std::uint8_t>(0xFF));
    Check("white from left shoulder", guest.analogButtons[5],
          static_cast<std::uint8_t>(0xFF));
    Check("left trigger", guest.analogButtons[6], static_cast<std::uint8_t>(37));
    Check("right trigger", guest.analogButtons[7], static_cast<std::uint8_t>(219));
    Check("left thumb X", guest.leftThumbX, static_cast<std::int16_t>(-12345));
    Check("left thumb Y", guest.leftThumbY, static_cast<std::int16_t>(23456));
    Check("right thumb X", guest.rightThumbX, static_cast<std::int16_t>(32767));
    Check("right thumb Y", guest.rightThumbY, static_cast<std::int16_t>(-32768));
    Check("translation does not invent packet", guest.packetNumber,
          static_cast<std::uint32_t>(0));

    HostInput::TranslateXInputGamepad({}, guest);
    Check("neutral buttons", guest.buttons, static_cast<std::uint16_t>(0));
    Check("neutral left trigger", guest.analogButtons[6], static_cast<std::uint8_t>(0));
    Check("neutral right trigger", guest.analogButtons[7], static_cast<std::uint8_t>(0));

    HostInput::GamepadState injected{};
    Check("parse injected state",
          HostInput::ParseInjectedGamepadState(
              "0x0010,255,1,2,3,4,5,6,7,-32768,32767,-123,456",
              injected),
          true);
    Check("parsed buttons", injected.buttons, static_cast<std::uint16_t>(0x0010));
    Check("parsed analog A", injected.analogButtons[0],
          static_cast<std::uint8_t>(255));
    Check("parsed analog right trigger", injected.analogButtons[7],
          static_cast<std::uint8_t>(7));
    Check("parsed left thumb X", injected.leftThumbX,
          static_cast<std::int16_t>(-32768));
    Check("parsed left thumb Y", injected.leftThumbY,
          static_cast<std::int16_t>(32767));
    Check("parsed right thumb X", injected.rightThumbX,
          static_cast<std::int16_t>(-123));
    Check("parsed right thumb Y", injected.rightThumbY,
          static_cast<std::int16_t>(456));
    Check("reject button overflow",
          HostInput::ParseInjectedGamepadState("0x10000", injected), false);
    Check("reject analog overflow",
          HostInput::ParseInjectedGamepadState("0,256", injected), false);
    Check("reject positive axis overflow",
          HostInput::ParseInjectedGamepadState(
              "0,0,0,0,0,0,0,0,0,32768", injected),
          false);
    Check("reject negative axis overflow",
          HostInput::ParseInjectedGamepadState(
              "0,0,0,0,0,0,0,0,0,-32769", injected),
          false);
    Check("reject malformed injected state",
          HostInput::ParseInjectedGamepadState("0,12x", injected), false);

    HostInput::InjectedGamepadSequence sequence;
    HostInput::InputSwapClock clock;
    clock.Publish(80);
    Check("first read defines swap zero", clock.Position(), 0u);
    Check("extra polls do not advance input", clock.Position(), 0u);
    clock.Publish(83);
    Check("swaps without reads advance input", clock.Position(), 3u);
    Check("first read stays anchored to the presentation", clock.Origin(), 80u);
    HostInput::InputSwapClock wrapping;
    wrapping.Publish(UINT32_MAX);
    Check("last swap before wrap", wrapping.Position(), 0u);
    wrapping.Publish(1);
    Check("swap position survives wrap", wrapping.Position(), 2u);
    Check("parse injected sequence",
          sequence.Parse("100@0x0;200@0x10,255;250@0x0"), true);
    Check("injected sequence size", sequence.Size(), static_cast<std::size_t>(3));
    Check("sequence before first frame", sequence.FrameIndexAt(99), sequence.Size());
    Check("sequence before first buttons", sequence.StateAt(99).buttons,
          static_cast<std::uint16_t>(0));
    Check("sequence first frame", sequence.FrameIndexAt(100),
          static_cast<std::size_t>(0));
    Check("sequence first frame persists", sequence.FrameIndexAt(199),
          static_cast<std::size_t>(0));
    Check("sequence second buttons", sequence.StateAt(200).buttons,
          static_cast<std::uint16_t>(0x0010));
    Check("sequence second analog A", sequence.StateAt(249).analogButtons[0],
          static_cast<std::uint8_t>(255));
    Check("sequence last frame", sequence.FrameIndexAt(250),
          static_cast<std::size_t>(2));
    Check("sequence last frame persists", sequence.FrameIndexAt(999),
          static_cast<std::size_t>(2));
    Check("sequence last buttons", sequence.StateAt(999).buttons,
          static_cast<std::uint16_t>(0));
    Check("reject equal timestamps", sequence.Parse("100@0;100@1"), false);
    Check("reject decreasing timestamps", sequence.Parse("100@0;99@1"), false);
    Check("reject trailing separator", sequence.Parse("100@0;"), false);
    Check("reject malformed frame", sequence.Parse("100@@0"), false);
    Check("failed parse preserves sequence", sequence.Size(),
          static_cast<std::size_t>(3));
    Check("failed parse preserves state", sequence.StateAt(200).buttons,
          static_cast<std::uint16_t>(0x0010));

    std::string recording;
    for(unsigned i = 0; i < 1024; ++i)
    {
        if(i)
            recording += ';';
        recording += std::to_string(i) + (i % 2 ? "@0,255" : "@0");
    }
    Check("replay a long fight", sequence.Parse(recording), true);
    Check("reject recording overflow", sequence.Parse(recording + ";1024@0"), false);
    Check("last analog button survives overflow", sequence.StateAt(1023).analogButtons[0], 255);

    Check("host input initially stopped", HostInput::IsInitialized(), false);
    Check("host input initialize", HostInput::Initialize(), true);
    Check("host input initialized", HostInput::IsInitialized(), true);
    const std::uint32_t connectedMask = HostInput::GetConnectedMask();
    std::printf("INFO connected XInput mask=0x%X\n", connectedMask);
    if((connectedMask & 1u) != 0)
    {
        HostInput::GamepadState physicalState{};
        const bool polled = HostInput::Poll(0, physicalState);
        std::printf("INFO port0 poll=%d packet=%u buttons=0x%04X LT=%u RT=%u\n",
                    polled ? 1 : 0, physicalState.packetNumber,
                    physicalState.buttons, physicalState.analogButtons[6],
                    physicalState.analogButtons[7]);
        Check("physical port0 zero rumble", HostInput::SetRumble(0, 0, 0),
              static_cast<std::uint32_t>(0));
    }
    HostInput::Shutdown();
    Check("host input shutdown", HostInput::IsInitialized(), false);

    Check("enable keyboard", SelectKeyboardPort("1"), 0);
    Check("keyboard initialize", HostInput::Initialize(), true);
    Check("keyboard connected", HostInput::GetConnectedMask() & 1u, 1u);
    HostInput::SetKeyboardKey('D', true);
    Check("keyboard poll", HostInput::Poll(0, keyboardState), true);
    Check("keyboard strafe", keyboardState.leftThumbX, 32767);
    const auto packet = keyboardState.packetNumber;
    HostInput::SetKeyboardKey('D', true);
    Check("keyboard repeat poll", HostInput::Poll(0, keyboardState), true);
    Check("keyboard repeat packet", keyboardState.packetNumber, packet);
    HostInput::ReleaseKeyboardKeys();
    Check("keyboard release poll", HostInput::Poll(0, keyboardState), true);
    Check("keyboard released", keyboardState.leftThumbX, 0);
    Check("keyboard release packet", keyboardState.packetNumber, packet + 1);
    Check("keyboard rumble ignored", HostInput::SetRumble(0, 1, 1), 0u);
    HostInput::Shutdown();

    for(std::uint32_t port = 1; port < HostInput::MaxPorts; ++port)
    {
        const auto number = std::to_string(port + 1);
        Check("select keyboard port", SelectKeyboardPort(number.c_str()), 0);
        Check("alternate keyboard initialize", HostInput::Initialize(), true);
        HostInput::NotifyDeviceChange();
        const auto mask = 1u << port;
        Check("keyboard survives device change", HostInput::GetConnectedMask() & mask, mask);
        Check("alternate keyboard poll", HostInput::Poll(port, keyboardState), true);
        Check("new port starts neutral", keyboardState.leftThumbY, 0);
        HostInput::SetKeyboardKey('W', true);
        Check("alternate keyboard movement", HostInput::Poll(port, keyboardState), true);
        Check("selected port moves", keyboardState.leftThumbY, 32767);
        Check("alternate keyboard rumble ignored", HostInput::SetRumble(port, 1, 1), 0u);
        HostInput::Shutdown();
    }

    if(g_failures == 0)
    {
        std::puts("PASS host input translation");
    }
    return g_failures;
}
