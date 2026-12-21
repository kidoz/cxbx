# Game compatibility

[Reference](README.md)

This table records an automated boot smoke test performed on 2026-07-26 with
the emulator build used for that run. Each game was observed for a nominal
30-second run unless it exited earlier. An unresponsive window could extend the
wall-clock duration of the capture attempt.

Dated follow-ups in the table describe additional testing. The original smoke
test covers startup only. A successful match does not establish that an entire
game is playable.

| Game | Result | Observation |
|---|---|---|
| Arx Fatalis | Crashes | Exits during startup without a confirmed game frame. |
| Beyond Good And Evil | Unresponsive | Remains running, but the window becomes unresponsive and produces no confirmed game frame. |
| Big Mutha Truckers | Crashes | Exits during startup without a confirmed game frame. |
| Bloody Roar Extreme | Crashes | Exits before the first frame can be captured. |
| Capcom Fighting Evolution | Crashes | Exits during startup without a confirmed game frame. |
| King of Fighters 2002 | Completed offline Single Play and Team Play matches | Rechecked 2026-12-21. Title ID `534E0006` defaults to the raw NV2A software renderer and native network startup. Keyboard input (`CXBX_KEYBOARD_PAD=1`) controlled movement and attacks. Single Play reached Continue and Game Over. Team Play reached the result screen after three fighters, with audio output during combat. Combat ran at about 20–22 frames per second on the test host. **Option → Graphic → Mode → Arcade** improved the background and round text on the first stage. |
| Metal Slug 3 | Black screen | Remains running for the full test without visible game output. |
| Mortal Kombat: Deception Kollector's Edition | Crashes | Exits before the first frame can be captured. |
| Need For Speed: Underground | Crashes | Becomes unresponsive, shows a black screen, and then exits. |
| Samurai Shodown V | Completed an offline Arcade match | Rechecked 2026-12-21. The default profile for title ID `534E0004` uses the raw NV2A software renderer and native network startup. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected a fighter, moved and attacked. Both rounds ran through to Continue and Game Over with audio output. Speed varies by scene. |
| Soul Calibur 2 | Black screen | Remains running for the full test without visible game output. |
| Turok - Evolution | Reaches frontend | Completes the intro sequence, reaches the interactive save prompt, and remains running for the full test. |
| WhiteOut | Blank output | Remains running after showing a solid-blue frame and then a black screen. |

## Result meanings

- **Crashes**: the guest process exits with an unhandled error during startup.
- **Unresponsive**: the guest remains alive, but its window does not respond to
  capture attempts.
- **Black screen**: the guest remains alive without producing visible game
  content.
- **Blank output**: the guest presents only solid-color or empty frames.
- **Reaches frontend**: recognizable title frontend content renders and the
  guest remains alive, but gameplay was not exercised.
