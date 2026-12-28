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
| Metal Slug 3 | Reached Mission 1 | On 2026-12-25, two 45-second runs of `534E0002` with the [arcade plan](../../tools/arcade_progress.example.toml) and `--swap-input` showed Marco and enemies on the beach, with a score of 500. Thin lines crossed the image. The earlier black screen and stall did not recur in these two runs. Stage completion and sound remain unverified. |
| Mortal Kombat: Deception Kollector's Edition | Completed an original Mortal Kombat arcade match | Rechecked 2026-12-22 on Vulkan with title ID `4D570019`. On the bonus disc, **Play Mortal Kombat** opens the original arcade game. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected Kano, paused and resumed play, and won both rounds against Johnny Cage. The next fight against Raiden loaded in the same session. A separate match reached Game Over. Windows audio initialization failed, so both sessions ran silently. The main Deception game remains untested. |
| Need For Speed: Underground | Completed a Quick Race Circuit | Rechecked 2026-12-23 with title ID `45410047`, native D3D submission and Vulkan. In one 525-second session with `CXBX_KEYBOARD_PAD=1`, the Golf GTI finished fourth on Olympic Square in 3:17.71 over 2.25 miles. Race Stats showed a top speed of 77.30 mph. Restart, pause, resume and return to the main menu worked. The same session reached the first two-lap Underground event and accepted steering and throttle. The release build averaged 22.22 FPS over a 200-second race window on a Ryzen 9 9950X3D and RTX 5070 Ti with frame checksums and one screenshot per second. In separate 28-second samples on the starting grid, the release build averaged 16.51 FPS before the vertex processing changes and 18.75 FPS afterward. A 55-second process recording confirmed audio during driving. DirectSound had timed out in an earlier session. Career progression and saving remain unverified. |
| Need For Speed: Underground 2 | Renders intro and 3D garage menu showcase; race not reached | Tested 2026-12-26 with title ID `4541005A` (XDK 5849) on Vulkan with the native DSOUND profile and swap-timed controller input. The EA and THX logos, intro FMV, Press Start screen, and green 350Z garage showcase render cleanly. Input skips the logos and advances between menu screens, but menu text glyphs do not appear and blind navigation attempts remained in menu transitions without reaching a race. In-race gameplay, HUD, audio quality, and saving remain unverified. |
| Samurai Shodown V | Completed an offline Arcade match | Rechecked 2026-12-21. The default profile for title ID `534E0004` uses the raw NV2A software renderer and native network startup. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected a fighter, moved and attacked. Both rounds ran through to Continue and Game Over with audio output. Speed varies by scene. |
| Shadow the Hedgehog | Played the opening of Westopolis | On 2026-12-24 the US disc (`53450086`) reached Westopolis on Vulkan through **1P Game → Story Mode → New**. Let the subtitled movie finish. Shadow and Sonic displayed their colours, and buildings blocked the sky glow. The [input sequence](../../tools/shadow_westopolis.example.toml) with `compatibility.py --swap-input` exercised jumping, collecting rings, combat, pause and resume. The mission counter reached 1/45. A separate 320-second run verified stereo output. Startup can still fail while loading, and skipping the intro has been unreliable. Stage completion, saving and later levels remain unverified. |
| Soul Calibur 2 | Completed Arcade with Talim, reloaded unlocks and reached Extra Arcade Stage 3 | Rechecked 2026-12-27 with title ID `4E4D0003` and Vulkan. The [Arcade replay](../../tools/soul_calibur_arcade.example.toml) followed by live keyboard input reached all eight stages, Inferno's knockout, the ending and ranking. Extra Arcade and Talim's profile were available after restart. Stereo output is active. Combat runs below 60 Hz. The waterfront workaround omits some particles. Some menu images smear. Other routes and audio fidelity remain unverified. |
| Forza Motorsport | Drove a Honda Civic Si Coupe in Arcade on Maple Valley Raceway Short | Tested 2026-12-28 on Vulkan with title `4D53006E`. Launch `Forza.xbe`. The [Arcade sequence](../../tools/forza_motorsport.example.toml) created a profile and exercised car selection, throttle, steering, pause and resume. A second process loaded the saved profile and accepted keyboard input. Process audio was active in both channels. A separate 50-second race sample averaged 15.5 FPS on an RTX 5070 Ti. The sky appeared flat gray. Race completion and Career progression remain unverified. |
| Tao Feng: Fist of the Lotus | Completed a Versus match and played the opening Quest fight | On 2026-12-28 the release build ran title `4D530014` on Vulkan. The [Versus input sequence](../../tools/tao_feng.example.toml) exercised character selection, arena loading, pause, resume and attacks. A separate match between Exile and Wulong Goth reached **Fight Again** and the rematch accepted input. A white band obscured the result graphic behind the menu. A fresh process loaded a saved Quest and reached Master Sage's first fight against Exile with keyboard input and stereo output. Later Quest progression and two-player play remain unverified. |
| Turok - Evolution | All 15 chapter openings and a two-player match | Tested 2026-12-26 on Vulkan with `41430004`. The [opening replay](../../tools/turok_evolution.controller.toml) and a 430-second session covered movement, weapons, damage, death, pickups and pause/resume. A [fresh launch](../../tools/turok_evolution_save_reload.example.toml) read the 250-byte save. Level select reached gameplay in all 15 chapters, including flight. The [chapter replay](../../tools/turok_evolution_chapters.controller.toml) checks Chapters 13 and 6 with a copy of Game 1. A ten-minute split-screen match reached the scoreboard and returned to the title. Player two saw a flat blue-gray view when submerged. The starting view improved from 32.2 to 43.5 FPS over 512 frames on a Ryzen 9 9950X3D and RTX 5070 Ti. Continuous campaign progression and completion remain unverified. |
| WhiteOut | Playable in Quick Race | On 2026-12-23 two 155-second Vulkan runs of `4B4E0001` reached Quick Race after the visibility report allocation fix. Both showed the snowmobile moving on lap one at 62 seconds. The timed input later left it against a barrier. In a separate 233-second session on 2026-12-22, a one-lap race at Trojan Park reached Race Results, the replay played, and Jackson Ridge loaded and accepted pause and resume. The race ended before the player crossed the line. With `CXBX_KEYBOARD_PAD=1`, Enter starts or pauses, Space selects or accelerates, and A and D steer. Some particles and textures render incorrectly. The audio trace recorded underruns. Career mode and saving remain unverified. |

## Progress checks on 2026-12-25

Soul Calibur 2 reached Mode Select at present 2,400 in one of six
recordings with different timed inputs and fresh data. The [menu
check](../../tools/soul_calibur_menu.reference.toml) matched that recording
and rejected the other five. Some routes completed every input checkpoint
while still alternating between the save prompts. None of these attempts
verified the Stage 2 transition. Those attempts preceded the audio and
thread changes.

On a fresh run, create save data and select **Options → Game Settings**.
Set the difficulty to Easy and the one-player fight count to 1. Choose
**Original → Arcade → Talim**. Opponents vary. A 280-second live run
defeated Cassandra, Nightmare and Astaroth. Stage 2 accepted attacks,
pause and resume. Stage 4 showed damage against Mitsurugi. The original
256-state recorder overflowed, so these observations came from live
screenshots and guest state.

The expanded recorder exported a [531-state Arcade route](../../tools/soul_calibur_arcade.example.toml)
from a second run. The recording paused against Nightmare in Stage 2.
Two fresh replays matched all 531 states through poll 6,775, beat Taki
and paused against Kilik and Nightmare in Stage 2. Check the stage and pause menu
visually because the input checks alone cannot prove a win.

The [fixed-function rendering changes](../explanation/vulkan-backend.md#raw-fixed-function-geometry)
restored texture detail on the stage and fighters. Talim knocked out Taki
in the castle arena and paused against Raphael in the library. In another
run Talim beat Cassandra, then fought Kilik on the wooden stage. Both
fighters remained visible there during attacks. The Cassandra fight
showed black rectangles around effects. This longer first fight also
meant that the last Start press landed before the second fight began.
All 531 input states matched, but the second fight continued without pausing.

In a 720-second run, control returned to the keyboard after poll 6,775
with the game paused against Kilik. Talim beat Inferno at an in-game time
of 2:07.70. The ending, ranking and unlock screens followed. Only the
531-state prefix was verified against the recording. The live portion
exceeded the recorder's capacity. The game updated both 16 KiB data
files. A separate process loaded a copy of that save after a fix for
an absent file completion callback. Extra Arcade appeared in Mode Select
and Talim's profile opened in the Museum.

With a copy of that save, live play in Extra Arcade reached Stage 3
against Spawn. The [short replay](../../tools/soul_calibur_extra.controller.toml)
checks the first 155 states through poll 3,353. In a separate 100-second
run all 155 matched and the first opponent was Kilik. The median wall
time over Vulkan intervals 3,250 through 3,749 was 18.28 ms.

At character select, intervals 1,700 through 1,949 included 196 frames
with 211 draws in each of two runs. Keeping both palette variants reduced
uploads on every such frame from three to one and transferred 4 MiB less.
Median texture processing fell from 1.48 to 0.38 ms. Median frame time
remained about 16.7 ms at this menu.

The [Practice recording](../../tools/soul_calibur_practice.controller.toml)
selects Talim and Raphael in the same arena. Across 1,000 idle combat
intervals from 4,000 through 4,999, median wall time went from 20.68 to
18.41 ms after surface clipping, strip batching and vertex reuse. The
95th percentile went from 22.70 to 19.09 ms. The median number of Vulkan
draws fell from 695 to 339. A repeat measured 18.28 ms at the median
and 18.99 ms at the 95th percentile. The character-select sample matched
exactly. Four combat frames differed near the fighters in the first
comparison. The repeat also showed different positions of the moving
platform and gears. These samples cover an idle scene on one host.
The [attack replay](../../tools/soul_calibur_combo.controller.toml)
also reproduced the 49 damage total from live play and had 105 seconds
of active process audio during presentation in a 128-second run.

With [specialized Vulkan combiners](../explanation/vulkan-backend.md#common-register-combiners),
the same 4,000–4,999 Practice window averaged 59.94 FPS on a GeForce
RTX 5070 Ti. The [quick replay](../../tools/soul_calibur_quick_practice.controller.toml)
reduces the test duration from 107 to 74 seconds on this host. Over
intervals 2,650–3,649, the same-path comparison measured the following.

| Quick Practice | FPS | Median frame | 95th percentile | 99th percentile | Mean GPU |
|---|---:|---:|---:|---:|---:|
| Before specialization | 56.48 | 17.65 ms | 18.41 ms | 19.09 ms | 3.57 ms |
| After specialization | 59.88 | 16.67 ms | 17.03 ms | 20.39 ms | 0.69 ms |

Both runs had a median of 339 draws. The 99th percentile increased and
the slower intervals included a 33.5 ms frame. The first visual difference
was at character select. At frame 2,800 the fighters were in different
idle poses and 4,555 of 307,200 pixels changed. The new build also
reproduced the 23 and 49 damage totals in two attack replays. In the
second, intervals 5,550–5,749 averaged 60.00 FPS with a 17.39 ms 95th
percentile and a 33.40 ms 99th percentile. These checks cover one arena
and do not establish a sustained rate in other modes.

On 2026-12-27 the [quick Practice check](../../tools/soul_calibur_quick_practice.controller.toml)
showed floorboards disappearing for one frame at a time. Four of the 48
consecutive frames from 2,800 through 2,847 exposed the machinery below.
After separating Vulkan combiner draws on vertically supersampled targets,
the boards stayed visible in all 48 frames of a repeat on the RTX 5070 Ti.
The same run averaged 59.88 FPS over intervals 2,650–3,649, with 1.74 ms
mean GPU time. With this fix Talim beat Inferno at 2:21.01 and reached
the ending and ranking. The window had no drawable area for about 37
seconds during Stages 3 and 4, so those visuals were only partly checked.

In a separate [waterfront replay](../../tools/soul_calibur_waterfront.controller.toml),
some particles inherited disabled texturing or a square texture from the
previous effect. The Soul Calibur II profile now omits those specific
quads on the GPU path. Their intended texture binding remains unresolved.
In frames 2,843 through 2,906 the black and white rectangles disappeared.
Blue weapon trails, hit sparks and the 49-damage combo remained visible.

In the castle fight against Taki, [Vulkan intervals](title-run.md#frame-performance)
3,600 through 4,099 had median times of 20.81 and 19.71 ms in two runs
with mapped vertex streams and face culling. Their 95th percentiles were
24.41 and 21.66 ms. An earlier diagnostic build measured 23.09 ms at
the median and 25.57 ms at the 95th percentile. The earlier run included
extra logging and draw counts varied. These samples describe the scene
and cannot isolate the speedup from a single change.

The earlier disc warning coincided with `IDirectSoundBuffer_Play`
failing after all 192 2D voices were allocated. With idle voice
notifications and fence writeback enabled, the Stage 4 sample showed
172 free voices and no fence timeouts. This checks audio resource
management only.

Before host mixing, a 160-second process capture detected no active
seconds. With buffer mixing, three 100-second Extra Arcade captures
reported 80, 82 and 82 active seconds. The last had 81 active seconds
during presentation, a peak of -5.11 dBFS and no reported capture
discontinuities. A 34-second muted control detected no active seconds.
These measurements check output activity. The mixer supports mono and
stereo Xbox ADPCM and 16-bit PCM buffers with pitch interpolation and
looping. It approximates the first two sends and omits the programmable
DSP, envelopes and streaming voices. Audio fidelity remains unverified.

Shadow the Hedgehog reached Westopolis in a 250-second replay. The
mission counter showed 3/45 and the ring count reached 21. In four
separate [short startup attempts](../../tools/shadow_startup.example.toml),
two passed, one exited with an access violation before the first Start
press and one reached the movie with an image difference at present 1,020.
The first pair overlapped other guest activity. Neither launch in the
second, isolated pair crashed.

The original build also crashed once in six 14-second launches alongside
Soul Calibur 2. After the thread changes, six of six reached presentation
192 on each of two builds, before and after the recorder expansion. Three
pairs of 50-second startup runs under load all reached the opening movie.
Four passed the automated checks. Two were inconclusive because the
frame at presentation 800 differed within their pair, even though the
captures showed the title prompt. No startup fault recurred in this
sample. The original crash remains intermittent and its cause is unproven.

Need for Speed Underground reached the automatic transmission prompt
and Quick Race HUD in three recordings. The [visual checkpoints](../../tools/nfs_underground.reference.toml)
matched the prompt at presents 1,950, 2,050 and 1,700, then the HUD at
2,900, 2,800 and 2,400 respectively. The third recording used the
revised samples during the run. The car could hit a barrier or drive the
wrong way after the start. Career progression and saving remain unverified.

After the rendering changes, a 132-second Underground check matched the
transmission prompt at present 1,850 and the race HUD at 2,600. The Golf
reached the first turn and stopped against a wall.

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
