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
| Arx Fatalis | Reached in-game inventory | A recorded 2026-12-21 Vulkan run showed the inventory over a rendered dungeon at 90 seconds and exited with code 0 after about 94 seconds. An earlier run faulted during startup. Stability beyond this point remains unverified. |
| Beyond Good And Evil | Playable in the opening fight | On 2026-12-24, a 245-second Vulkan run of `55530018` reached the lighthouse fight from New Game. [Timed controller input](../../tools/beyond_good_and_evil.example.toml) moved Jade, struck enemies with her staff and freed a child. The health display updated as Jade took damage and the fight restarted after she fell. The session averaged 24.9 FPS from 160 to 220 seconds. Some cutscene transitions squeezed the picture horizontally. Audio was very quiet for 90 seconds during the introduction and active during combat. Later levels and saving remain unverified. |
| Big Mutha Truckers | Renders the opening sequence | On 2026-12-24, a 75-second replay of recorded [Start and A inputs](../../tools/truckers_startup.example.toml) on `454D0002` reached the city, trailer and road. D16 registered as a 256 by 256 depth surface. The empty surface placeholders and X1R5G5B5 no longer generated format warnings. Some scenes remained dark. Driving and sound quality remain unverified. |
| Bloody Roar Extreme | Won a default-length Arcade match and reached Stage 2 | Rechecked 2026-12-24 with Vulkan and scripted controller input. Yugo defeated Long and fought Shenlong in Stage 2. Both fighters transformed during the first match. Training reached Yugo versus Shina at Asian Gate. Process audio recordings confirmed that music advanced through character selection and combat without the previous two-second repeat. A separate Yugo versus Uriko run averaged 60 FPS over 4,957 presentations during gameplay on the test machine. Earlier checks covered the Continue prompt, returning to the title screen and reading back a 4,096-byte save. Later stages, lighting accuracy and audio fidelity remain unverified. |
| Burnout 3: Takedown | Completed a three-lap Single Event race | Tested 2026-12-23 with the USA release (`4541005B`) and Vulkan. The Compact Type 1 finished sixth at Silver Lake with 1,865 points and two takedowns. The game saved a profile, returned to Race Options and loaded the profile on the next launch. Pause, resume and restart also worked. With `CXBX_KEYBOARD_PAD=1`, Enter starts or pauses, Space selects or boosts, O accelerates, U brakes and A/D steer. The first minute of racing averaged 32.5 FPS on a Ryzen 9 9950X3D and RTX 5070 Ti. Fog and lighting are approximate. Windows audio was unavailable during the full race. A later run with the audio device active verified sound during driving and successful window restoration during training and while paused. World Tour remains unverified. |
| Capcom Fighting Evolution | Completed a match and reached new opponents | On 2026-12-22, a 315-second Vulkan run with timed input showed Ryu and Guile against Chun-Li and Hauzer. The next match showed Guile and Sakura with 50,000 points on the scoreboard. The picture filled the 1280 by 960 client area. Audio output remains unverified. |
| Dolphin Demos | Completed a standalone session | Verified 2026-12-22 with the XDK 5849 demo on Vulkan. The dolphin, bubbles, moving light patterns, fog and seabed rendered during an 85-second session. The demo displayed about 60 FPS. With `CXBX_KEYBOARD_PAD=1`, Enter (Start) paused and resumed the scene. Space (A) closed the standalone demo cleanly. |
| King of Fighters 2002 | Completed offline Single Play and Team Play matches | Rechecked 2026-12-21. Title ID `534E0006` uses native D3D submission and network startup with the NV2A software renderer. Single Play with Normal graphics showed the windmill stage, spectators and fighters through both rounds. After Game Over, the same session returned to Mode Select and started another fight with Arcade graphics on the garden stage. Keyboard input (`CXBX_KEYBOARD_PAD=1`) controlled movement and attacks. On a Ryzen 9 9950X3D, Practice mode on Stage A1 with Kyo and Iori standing averaged 48.1 FPS over 75 seconds, up from 29.6 FPS over 25 seconds before the rasterizer changes. Profiling and frame checksums were off. A separate 20-second run with movement and attacks averaged 47.3 FPS. An earlier Team Play run reached the result screen after three fighters, with audio during combat. |
| Metal Slug 3 | Black screen | On 2026-12-22 the guest remained active for 45 seconds without visible output. A second run recorded three presentations at startup and then a stall. |
| Mortal Kombat: Deception Kollector's Edition | Completed an original Mortal Kombat arcade match | Rechecked 2026-12-22 on Vulkan with title ID `4D570019`. On the bonus disc, **Play Mortal Kombat** opens the original arcade game. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected Kano, paused and resumed play, and won both rounds against Johnny Cage. The next fight against Raiden loaded in the same session. A separate match reached Game Over. Windows audio initialization failed, so both sessions ran silently. The main Deception game remains untested. |
| Need For Speed: Underground | Completed a Quick Race Circuit | Rechecked 2026-12-23 with title ID `45410047`, native D3D submission and Vulkan. In one 525-second session with `CXBX_KEYBOARD_PAD=1`, the Golf GTI finished fourth on Olympic Square in 3:17.71 over 2.25 miles. Race Stats showed a top speed of 77.30 mph. Restart, pause, resume and return to the main menu worked. The same session reached the first two-lap Underground event and accepted steering and throttle. The release build averaged 22.22 FPS over a 200-second race window on a Ryzen 9 9950X3D and RTX 5070 Ti with frame checksums and one screenshot per second. In separate 28-second samples on the starting grid, the release build averaged 16.51 FPS before the vertex processing changes and 18.75 FPS afterward. A 55-second process recording confirmed audio during driving. DirectSound had timed out in an earlier session. Career progression and saving remain unverified. |
| Samurai Shodown V | Completed an offline Arcade match | Rechecked 2026-12-21. The default profile for title ID `534E0004` uses the raw NV2A software renderer and native network startup. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected a fighter, moved and attacked. Both rounds ran through to Continue and Game Over with audio output. Speed varies by scene. |
| Shadow the Hedgehog | Played the opening of Westopolis | On 2026-12-24 the US disc (`53450086`) reached Westopolis on Vulkan through **1P Game → Story Mode → New**. Let the subtitled movie finish. Shadow and Sonic displayed their colours, and buildings blocked the sky glow. The [input sequence](../../tools/shadow_westopolis.example.toml) with `compatibility.py --swap-input` exercised jumping, collecting rings, combat, pause and resume. The mission counter reached 1/45. A separate 320-second run verified stereo output. Startup can still fail while loading, and skipping the intro has been unreliable. Stage completion, saving and later levels remain unverified. |
| Soul Calibur 2 | In-game, slow | Rechecked 2026-12-21 with title ID `4E4D0003` and Vulkan. Talim beat Cassandra in both rounds of Arcade Stage 1. A recurring disc warning blocked Stage 2. Practice mode against Raphael accepted attacks and position resets. Lighting and shadows render incorrectly. Audio and saving were unverified. |
| Turok - Evolution | In-game, slow | Rechecked 2026-12-22 with title ID `41430004` and Vulkan. A 128-second session reached Chapter 1, Into the Jungle. Timed controller input moved the player, turned the camera, swung the club, and paused and resumed gameplay twice. The weapon and foliage now show their textures. At the starting position, the last 512 frames of matched 80-second runs averaged 11.2 FPS before the changes and 19.8 FPS afterward on a Ryzen 9 9950X3D and RTX 5070 Ti. Two intermediate builds failed during loading. Longer sessions and later levels remain unverified. |
| WhiteOut | Playable in Quick Race | On 2026-12-23 two 155-second Vulkan runs of `4B4E0001` reached Quick Race after the visibility report allocation fix. Both showed the snowmobile moving on lap one at 62 seconds. The timed input later left it against a barrier. In a separate 233-second session on 2026-12-22, a one-lap race at Trojan Park reached Race Results, the replay played, and Jackson Ridge loaded and accepted pause and resume. The race ended before the player crossed the line. With `CXBX_KEYBOARD_PAD=1`, Enter starts or pauses, Space selects or accelerates, and A and D steer. Some particles and textures render incorrectly. The audio trace recorded underruns. Career mode and saving remain unverified. |

## Timed runs on 2026-12-23 and 2026-12-24

The [timed input plan](../../tools/game_regression.example.toml) reached a
fight and a knockout in Samurai Shodown V during a 300-second run. Allow
time for loading before classifying a short run as a black screen.

On 2026-12-24, the [two-title check](../../tools/av_regression.example.toml)
recorded 65 seconds of overlapping audio and presentation in a 75-second
Big Mutha Truckers run and 77 seconds in a 90-second WhiteOut run. All six
captures cleared their [brightness floors](../how-to/compare-title-runs.md#catch-dark-frames).
At frame 2,100 WhiteOut showed the sled moving on lap one with snow spray.
A large gray area and a dark rider silhouette were still visible.

| Title | Empty queues | Same stream refilled | Quiet intervals in the mix | Longest quiet interval |
| --- | ---: | ---: | ---: | ---: |
| Big Mutha Truckers | 2 | 1 | 2 | 400 ms |
| WhiteOut | 14 | 13 | 3 | 380 ms |

Neither title had a full quiet second with presentation progress after
audio started. The [10 ms measurement](title-run.md) detected shorter
pauses between active blocks. Both traces completed without dropped
records. The measurements do not identify the cause of the pauses or
establish lip-sync.

Two 155-second WhiteOut runs reached Quick Race. The 95th percentile frame
interval measured 61.72 ms before the Vulkan upload change and 48.29 ms
afterwards. Median intervals were 31.12 and 31.35 ms. The runs used different
builds and followed different paths in the race. Repeat on the same build
configuration and route before drawing performance conclusions.

### WhiteOut display resolve

Two 70-second runs per build replayed the same controller polls. The
comparison covers the raw NV2A display changes from `cf5bb6d` to
`2c40c5f` on a GeForce RTX 5070 Ti. All four input recordings matched.
The runs used the frame profiler without screenshot or audio capture.

| Metric | Before | With AA1 reuse |
| --- | ---: | ---: |
| Profiled frames, both runs | 6,240 | 6,332 |
| GPU readbacks per frame | 3.36 | 2.61 |
| Queue submissions per frame | 4.36 | 3.61 |
| Uploaded MB per frame | 2.65 | 0.68 |
| Median frame intervals in ms | 17.80, 17.47 | 17.77, 17.86 |
| 95th percentile intervals in ms | 31.33, 33.93 | 33.10, 32.61 |

The [AA1 display path](../explanation/vulkan-backend.md) avoided a
2,457,600-byte upload and a second readback at frame 1,000 in each replay.
The race can follow different paths even with identical inputs. The
measurements support reduced transfers. Frame intervals remained similar.

## Result meanings

- **Crashes**: the guest process exits with an unhandled error during startup.
- **Unresponsive**: the guest remains alive, but its window does not respond to
  capture attempts.
- **Black screen**: the guest remains alive without producing visible game
  content.
- **Blank output**: the guest presents only solid-color or empty frames.
- **Reaches frontend**: recognizable title frontend content renders and the
  guest remains alive, but gameplay was not exercised.
