// xinput_state -- end-to-end XAPI input HLE with headless injection: the
// runner sets CXBX_INPUT_POLL_SEQUENCE (see probe.toml). The probe checks
// that automatic reads and explicit manual polls consume reports
// through the genuine XDK 5849 xapilib entry points.
//
// Injected state (probe.toml must match):
//   The first four samples have buttons=0x0004, followed by 0x0008 and 0x0002.
//   -> wButtons = 0x0004 (D-pad left), analog A = 255.
// This is the same mechanism scripted menu navigation will use.
#include "xdk_xtrace.h"

#define EXPECT_BUTTONS 0x0004
#define EXPECT_A       255

void __cdecl main()
{
    xt_begin("xinput_state");

    DWORD ins = 0xFFFFFFFF, rem = 0xFFFFFFFF;
    BOOL changed = XGetDeviceChanges(XDEVICE_TYPE_GAMEPAD, &ins, &rem);
    xt_chk("xi.first_changes", 1,
           changed && (ins & 1) != 0 && rem == 0);

    // Device enumeration: the HLE reports one gamepad on port 0.
    DWORD devices = XGetDevices(XDEVICE_TYPE_GAMEPAD);
    xt_chk("xi.getdevices_port0", 1, (devices & 1) != 0);

    ins = 0xFFFFFFFF;
    rem = 0xFFFFFFFF;
    changed = XGetDeviceChanges(XDEVICE_TYPE_GAMEPAD, &ins, &rem);
    xt_chk("xi.changes_after_snapshot", 1,
           !changed && ins == 0 && rem == 0);

    HANDLE hPad = XInputOpen(XDEVICE_TYPE_GAMEPAD, XDEVICE_PORT0,
                             XDEVICE_NO_SLOT, NULL);
    xt_chk("xi.open_ok", 1, hPad != NULL);
    if(hPad == NULL)
    {
        xt_end_and_exit();
    }

    XINPUT_CAPABILITIES caps;
    ZeroMemory(&caps, sizeof(caps));
    xt_chk("xi.caps_ok", 1,
           XInputGetCapabilities(hPad, &caps) == ERROR_SUCCESS &&
               caps.SubType == XINPUT_DEVSUBTYPE_GC_GAMEPAD);
    xt_chk("xi.caps_analog", 1,
           caps.In.Gamepad.bAnalogButtons[0] == 255 &&
               caps.In.Gamepad.bAnalogButtons[6] == 255 &&
               caps.In.Gamepad.bAnalogButtons[7] == 255);

    XINPUT_STATE state;
    ZeroMemory(&state, sizeof(state));
    DWORD ret = XInputGetState(hPad, &state);
    xt_chk("xi.getstate_ok", 1, ret == ERROR_SUCCESS);
    xt_emitf("EV   xi.state packet=%u wButtons=0x%04X A=%u",
             state.dwPacketNumber, state.Gamepad.wButtons,
             state.Gamepad.bAnalogButtons[0]);
    xt_chk("xi.buttons_injected", 1, state.Gamepad.wButtons == EXPECT_BUTTONS);
    xt_chk("xi.analog_a_injected", 1,
           state.Gamepad.bAnalogButtons[0] == EXPECT_A);

    // An unchanged input report keeps its packet number. Titles use a change
    // in this value to avoid reprocessing identical state.
    DWORD packet1 = state.dwPacketNumber;
    XInputGetState(hPad, &state);
    xt_chk("xi.packet_stable_without_change", 1,
           state.dwPacketNumber == packet1);

    ins = 0;
    rem = 0;
    changed = XGetDeviceChanges(XDEVICE_TYPE_GAMEPAD, &ins, &rem);
    xt_chk("xi.changes_removal", 1,
           changed && ins == 0 && (rem & 1) != 0);
    xt_chk("xi.removed_handle_disconnected", 1,
           XInputGetState(hPad, &state) == ERROR_DEVICE_NOT_CONNECTED);

    ins = 0;
    rem = 0;
    changed = XGetDeviceChanges(XDEVICE_TYPE_GAMEPAD, &ins, &rem);
    xt_chk("xi.changes_reinsertion", 1,
           changed && (ins & 1) != 0 && rem == 0);
    xt_chk("xi.stale_handle_disconnected", 1,
           XInputGetState(hPad, &state) == ERROR_DEVICE_NOT_CONNECTED);

    HANDLE hReconnectedPad = XInputOpen(XDEVICE_TYPE_GAMEPAD, XDEVICE_PORT0,
                                        XDEVICE_NO_SLOT, NULL);
    xt_chk("xi.reopen_ok", 1, hReconnectedPad != NULL);
    xt_chk("xi.reopen_new_generation", 1,
           hReconnectedPad != NULL && hReconnectedPad != hPad);
    xt_chk("xi.reconnected_state", 1,
           hReconnectedPad != NULL &&
               XInputGetState(hReconnectedPad, &state) == ERROR_SUCCESS);

    if(!xt_is_hle_patched((const void*)XInputPoll) ||
       !xt_is_hle_patched((const void*)XInputSetState))
    {
        xt_chk("xi.feedback_poll_hooks", 1, 0);
        xt_end_and_exit();
    }
    xt_chk("xi.auto_poll", ERROR_SUCCESS, XInputPoll(hReconnectedPad));
    xt_chk("xi.null_feedback", ERROR_INVALID_PARAMETER, XInputSetState(hReconnectedPad, NULL));
    static XINPUT_FEEDBACK feedback;
    xt_chk("xi.stale_feedback", 1, XInputSetState(hPad, &feedback) == ERROR_DEVICE_NOT_CONNECTED);
    feedback.Header.hEvent = INVALID_HANDLE_VALUE;
    xt_chk("xi.bad_event", ERROR_INVALID_HANDLE, XInputSetState(hReconnectedPad, &feedback));
    feedback.Header.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    xt_chk("xi.feedback_event", 1, feedback.Header.hEvent != NULL);
    ret = XInputSetState(hReconnectedPad, &feedback);
    xt_chk("xi.feedback_pending", ERROR_IO_PENDING, ret);
    const DWORD wait = WaitForSingleObject(feedback.Header.hEvent, 1000);
    xt_chk("xi.feedback_signal", WAIT_OBJECT_0, wait);
    xt_chk("xi.feedback_complete", ERROR_SUCCESS, feedback.Header.dwStatus);
    if(wait != WAIT_OBJECT_0 && ret == ERROR_IO_PENDING)
    {
        xt_end_and_exit();
    }
    CloseHandle(feedback.Header.hEvent);
    feedback.Header.hEvent = NULL;
    ret = XInputSetState(hReconnectedPad, &feedback);
    xt_chk("xi.feedback_poll_pending", ERROR_IO_PENDING, ret);
    volatile DWORD* status = &feedback.Header.dwStatus;
    for(int i = 0; i < 200 && *status == ERROR_IO_PENDING; ++i)
    {
        Sleep(5);
    }
    xt_chk("xi.feedback_poll_complete", ERROR_SUCCESS, *status);

    // A delayed close from the old connection must leave the new handle usable.
    XInputClose(hPad);
    xt_chk("xi.live_after_stale_close", 1,
           hReconnectedPad != NULL &&
               XInputGetState(hReconnectedPad, &state) == ERROR_SUCCESS);
    XINPUT_POLLING_PARAMETERS manual;
    ZeroMemory(&manual, sizeof(manual));
    manual.bInputInterval = 8;
    manual.bOutputInterval = 8;
    HANDLE pad = XInputOpen(XDEVICE_TYPE_GAMEPAD, XDEVICE_PORT0, XDEVICE_NO_SLOT, &manual);
    xt_chk("xi.manual_poll", ERROR_SUCCESS, XInputPoll(pad));
    xt_chk("xi.manual_read", 1, XInputGetState(pad, &state) == ERROR_SUCCESS && state.Gamepad.wButtons == 8);
    const DWORD packet = state.dwPacketNumber;
    xt_chk("xi.manual_cached", 1, XInputGetState(pad, &state) == ERROR_SUCCESS && state.dwPacketNumber == packet && state.Gamepad.wButtons == 8);
    xt_chk("xi.manual_next", 1, XInputPoll(pad) == ERROR_SUCCESS && XInputGetState(pad, &state) == ERROR_SUCCESS && state.Gamepad.wButtons == 2);
    xt_chk("xi.independent_handles", 1, pad != hReconnectedPad);
    XInputClose(hReconnectedPad);
    xt_chk("xi.closed_invalid", ERROR_INVALID_HANDLE, XInputGetState(hReconnectedPad, &state));
    xt_chk("xi.manual_still_open", ERROR_SUCCESS, XInputGetState(pad, &state));
    XInputClose(pad);

    HANDLE hCombinedStale = XInputOpen(XDEVICE_TYPE_GAMEPAD, XDEVICE_PORT0,
                                       XDEVICE_NO_SLOT, NULL);
    ins = 0;
    rem = 0;
    changed = XGetDeviceChanges(XDEVICE_TYPE_GAMEPAD, &ins, &rem);
    xt_chk("xi.changes_remove_reinsert", 1,
           changed && (ins & 1) != 0 && (rem & 1) != 0);
    xt_chk("xi.combined_handle_disconnected", 1,
           XInputGetState(hCombinedStale, &state) == ERROR_DEVICE_NOT_CONNECTED);
    HANDLE hCombinedPad = XInputOpen(XDEVICE_TYPE_GAMEPAD, XDEVICE_PORT0,
                                     XDEVICE_NO_SLOT, NULL);
    xt_chk("xi.combined_reopen", 1,
           hCombinedPad != NULL && hCombinedPad != hCombinedStale &&
               XInputGetState(hCombinedPad, &state) == ERROR_SUCCESS);
    XInputClose(hCombinedStale);
    XInputClose(hCombinedPad);

    xt_end_and_exit();
}
