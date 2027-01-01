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
| Blinx - The Time Sweeper | Playable in Time Square, Stage 1 | On 2026-12-30, a 96-second Vulkan run of `4D530013` reached the first stage from New Game. With [timed controller input](../../tools/blinx.example.toml), Blinx moved, jumped and swept up two pieces of trash. Pause and resume worked twice. Process audio was active for 88 seconds. Separate runs loaded the saved game and verified that collecting four crystals awarded the PAUSE time control. Blinx could move while its countdown ran. The opening scene averaged 20.2 FPS over 61 frames on the test machine, up from 9.0 FPS with strip batching disabled. Stage completion and later levels remain unverified. |
| Bloody Roar Extreme | Won a default-length Arcade match and reached Stage 2 | Rechecked 2026-12-24 with Vulkan and scripted controller input. Yugo defeated Long and fought Shenlong in Stage 2. Both fighters transformed during the first match. Training reached Yugo versus Shina at Asian Gate. Process audio recordings confirmed that music advanced through character selection and combat without the previous two-second repeat. A separate Yugo versus Uriko run averaged 60 FPS over 4,957 presentations during gameplay on the test machine. Earlier checks covered the Continue prompt, returning to the title screen and reading back a 4,096-byte save. Later stages, lighting accuracy and audio fidelity remain unverified. |
| Burnout 3: Takedown | Completed a three-lap Single Event race | Tested 2026-12-23 with the USA release (`4541005B`) and Vulkan. The Compact Type 1 finished sixth at Silver Lake with 1,865 points and two takedowns. The game saved a profile, returned to Race Options and loaded the profile on the next launch. Pause, resume and restart also worked. With `CXBX_KEYBOARD_PAD=1`, Enter starts or pauses, Space selects or boosts, O accelerates, U brakes and A/D steer. The first minute of racing averaged 32.5 FPS on a Ryzen 9 9950X3D and RTX 5070 Ti. Fog and lighting are approximate. Windows audio was unavailable during the full race. A later run with the audio device active verified sound during driving and successful window restoration during training and while paused. World Tour remains unverified. |
| Capcom Fighting Evolution | Completed a match and reached new opponents | On 2026-12-22, a 315-second Vulkan run with timed input showed Ryu and Guile against Chun-Li and Hauzer. The next match showed Guile and Sakura with 50,000 points on the scoreboard. The picture filled the 1280 by 960 client area. Audio output remains unverified. |
| Darkwatch | Playable in the opening of The Wrong Train | On 2026-12-31, a Vulkan session with `43430016` and `CXBX_KEYBOARD_PAD=1` reached the second fight in The Wrong Train. The player broke the lock, crouched under both cannons, jumped the turrets, defeated the first enemy and recovered health. Pause, resume and checkpoint restart after death worked. A fresh process loaded the saved profile and returned to the first car. The release build averaged 45.3 FPS from 75 to 210 seconds and 20.0 FPS during combat from 445 to 485 seconds on a GeForce RTX 5070 Ti. In the [120-second scenario](../../tools/darkwatch.example.toml), the player passed both cannons and process audio was active for 87 seconds. Check the screenshots because movement timing varies. Chapter completion and later saves remain unverified. |
| Dolphin Demos | Completed a standalone session | Verified 2026-12-22 with the XDK 5849 demo on Vulkan. The dolphin, bubbles, moving light patterns, fog and seabed rendered during an 85-second session. The demo displayed about 60 FPS. With `CXBX_KEYBOARD_PAD=1`, Enter (Start) paused and resumed the scene. Space (A) closed the standalone demo cleanly. |
| King of Fighters 2002 | Completed offline Single Play and Team Play matches | Rechecked 2026-12-21. Title ID `534E0006` uses native D3D submission and network startup with the NV2A software renderer. Single Play with Normal graphics showed the windmill stage, spectators and fighters through both rounds. After Game Over, the same session returned to Mode Select and started another fight with Arcade graphics on the garden stage. Keyboard input (`CXBX_KEYBOARD_PAD=1`) controlled movement and attacks. On a Ryzen 9 9950X3D, Practice mode on Stage A1 with Kyo and Iori standing averaged 48.1 FPS over 75 seconds, up from 29.6 FPS over 25 seconds before the rasterizer changes. Profiling and frame checksums were off. A separate 20-second run with movement and attacks averaged 47.3 FPS. An earlier Team Play run reached the result screen after three fighters, with audio during combat. |
| Metal Slug 3 | Reached Mission 1 | On 2026-12-25, two 45-second runs of `534E0002` with the [arcade plan](../../tools/arcade_progress.example.toml) and `--swap-input` showed Marco and enemies on the beach, with a score of 500. Thin lines crossed the image. The earlier black screen and stall did not recur in these two runs. Stage completion and sound remain unverified. |
| Mortal Kombat: Deception Kollector's Edition | Completed an original Mortal Kombat arcade match | Rechecked 2026-12-22 on Vulkan with title ID `4D570019`. On the bonus disc, **Play Mortal Kombat** opens the original arcade game. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected Kano, paused and resumed play, and won both rounds against Johnny Cage. The next fight against Raiden loaded in the same session. A separate match reached Game Over. Windows audio initialization failed, so both sessions ran silently. The main Deception game remains untested. |
| Need For Speed: Underground | Completed a Quick Race Circuit | Rechecked 2026-12-23 with title ID `45410047`, native D3D submission and Vulkan. In one 525-second session with `CXBX_KEYBOARD_PAD=1`, the Golf GTI finished fourth on Olympic Square in 3:17.71 over 2.25 miles. Race Stats showed a top speed of 77.30 mph. Restart, pause, resume and return to the main menu worked. The same session reached the first two-lap Underground event and accepted steering and throttle. The release build averaged 22.22 FPS over a 200-second race window on a Ryzen 9 9950X3D and RTX 5070 Ti with frame checksums and one screenshot per second. In separate 28-second samples on the starting grid, the release build averaged 16.51 FPS before the vertex processing changes and 18.75 FPS afterward. A 55-second process recording confirmed audio during driving. DirectSound had timed out in an earlier session. Career progression and saving remain unverified. |
| Need For Speed: Underground 2 | Renders intro and 3D garage menu showcase; race not reached | Tested 2026-12-26 with title ID `4541005A` (XDK 5849) on Vulkan with the native DSOUND profile and swap-timed controller input. The EA and THX logos, intro FMV, Press Start screen, and green 350Z garage showcase render cleanly. Input skips the logos and advances between menu screens, but menu text glyphs do not appear and blind navigation attempts remained in menu transitions without reaching a race. In-race gameplay, HUD, audio quality, and saving remain unverified. |
| Prince of Persia - Warrior Within | Playable in the opening ship fight | On 2026-12-30, a 252-second Vulkan run of `5553003B` used [timed controller input](../../tools/warrior_within.example.toml) to create the PRINCE profile and start a Normal game. The Prince moved, jumped and attacked in the single weapon tutorial. Pause and resume worked twice. Combat averaged 18.1 FPS over 57 seconds on the test machine. Process audio was active for 233 seconds. A second run loaded the saved profile and confirmed blocking. The tutorial advanced to the weapon throw and Y–Y combo prompts. Later levels remain unverified. |
| Samurai Shodown V | Completed an offline Arcade match | Rechecked 2026-12-21. The default profile for title ID `534E0004` uses the raw NV2A software renderer and native network startup. With `CXBX_KEYBOARD_PAD=1`, keyboard input selected a fighter, moved and attacked. Both rounds ran through to Continue and Game Over with audio output. Speed varies by scene. |
| Shadow the Hedgehog | Played the opening of Westopolis | Rechecked 2026-12-29 with the US disc (`53450086`) on Vulkan through **Story Mode → New**. Let the subtitled movie finish on a fresh save: cutscenes accept Skip only once they have been viewed. The [input sequence](../../tools/shadow_westopolis.example.toml) with `compatibility.py --swap-input` reached the stage, and a live keyboard session exercised movement, jumping, rings, damage, death and respawn, the Doom's Eye event, the mission counter, pause and resume, the story-route map and quitting to the menu. Fourteen of fourteen launches started. Story Mode → New wrote `Save.dat` and `SaveMeta.xbx`, and a later guest read the save back unchanged and continued from it. A separate 320-second run verified stereo output. Creature shading follows the game's fixed-function character path, and camera-anchored effect strips submitted through `BeginPush`/`EndPush` now draw; neither has been compared with hardware. Stage completion, the results screen and later levels remain unverified. |
| Soul Calibur 2 | Completed Arcade with Talim, reloaded unlocks and reached Extra Arcade Stage 3 | Rechecked 2026-12-27 with title ID `4E4D0003` and Vulkan. The [Arcade replay](../../tools/soul_calibur_arcade.example.toml) followed by live keyboard input reached all eight stages, Inferno's knockout, the ending and ranking. Extra Arcade and Talim's profile were available after restart. Stereo output is active. Combat runs below 60 Hz. The waterfront workaround omits some particles. Some menu images smear. Other routes and audio fidelity remain unverified. |
| Forza Motorsport | Completed two-lap Arcade and Career races and reloaded saved Career progress | Rechecked 2026-12-29 on Vulkan with title `4D53006E` (launch `Forza.xbe`). Forza now enables Vulkan depth clamping so sky backdrop draws just past the far plane render; sunset cloud skies replace the previous flat gray clear color. The [Arcade sequence](../../tools/forza_motorsport.example.toml) passed with timed controller input (43/43 visible samples, process audio active for 94s with -0.13 dBFS peak and no audio issues). With `CXBX_KEYBOARD_PAD=1`, a Honda Civic Si Coupe finished both laps of Maple Valley Raceway Short (8th, total 3:58.361, best lap 1:44.802); keyboard pause, resume and restart also worked. In Career mode, the profile chose North America as home region, received 23,000 CR, bought a 2003 Lexus IS300 for 20,000 CR (3,000 CR left), and set A.I. Difficulty to Easy (-25% payout multiplier) in `SET DIFFICULTY`. It then completed both laps of the Career North American Open race on New York Circuit Short at Easy AI difficulty (8th, total 5:15.860, best lap 2:21.656, local scoreboard entry `5:15.860`). A fresh guest process read back the saved profile with the updated `Saved` timestamp, region `NORTH AMERICA`, 3,000 CR, the Lexus IS300, the `5:15.860` local scoreboard entry and `Easy` difficulty. Process audio was stereo and active during long sessions (peaks -0.13 and -4.17 dBFS). On an RTX 5070 Ti (another emulator session shared the host at times), frame profiling averaged 17.06 FPS over 6,313 frames of the completed Arcade race (median interval 58.37 ms) and 14.16 FPS over 6,941 frames of the Career race (median 69.95 ms); Maple Valley race time ran at roughly 0.5x wall time. Eighth-place finishes earned 0 CR (`Total Winnings 0 CR`) and left `Arcade %` and `Career %` at 0.0%, so podium finishes, cash rewards and event-win progression remain unverified. One of about 26 runs crashed in attract/menu audio at 174s in a native DSOUND volume call on a null buffer; two race sessions lasting 25 and 47 minutes had no guest crash. |
| Tao Feng: Fist of the Lotus | Completed a Versus match and played the opening Quest fight | On 2026-12-28 the release build ran title `4D530014` on Vulkan. The [Versus input sequence](../../tools/tao_feng.example.toml) exercised character selection, arena loading, pause, resume and attacks. A separate match between Exile and Wulong Goth reached **Fight Again** and the rematch accepted input. A white band obscured the result graphic behind the menu. A fresh process loaded a saved Quest and reached Master Sage's first fight against Exile with keyboard input and stereo output. Later Quest progression and two-player play remain unverified. |
| Turok - Evolution | All 15 chapter openings and a two-player match | Tested 2026-12-26 on Vulkan with `41430004`. The [opening replay](../../tools/turok_evolution.controller.toml) and a 430-second session covered movement, weapons, damage, death, pickups and pause/resume. A [fresh launch](../../tools/turok_evolution_save_reload.example.toml) read the 250-byte save. Level select reached gameplay in all 15 chapters, including flight. The [chapter replay](../../tools/turok_evolution_chapters.controller.toml) checks Chapters 13 and 6 with a copy of Game 1. A ten-minute split-screen match reached the scoreboard and returned to the title. Player two saw a flat blue-gray view when submerged. The starting view improved from 32.2 to 43.5 FPS over 512 frames on a Ryzen 9 9950X3D and RTX 5070 Ti. Continuous campaign progression and completion remain unverified. |
| WhiteOut | Playable in Quick Race | On 2026-12-23 two 155-second Vulkan runs of `4B4E0001` reached Quick Race after the visibility report allocation fix. Both showed the snowmobile moving on lap one at 62 seconds. The timed input later left it against a barrier. In a separate 233-second session on 2026-12-22, a one-lap race at Trojan Park reached Race Results, the replay played, and Jackson Ridge loaded and accepted pause and resume. The race ended before the player crossed the line. With `CXBX_KEYBOARD_PAD=1`, Enter starts or pauses, Space selects or accelerates, and A and D steer. Some particles and textures render incorrectly. The audio trace recorded underruns. Career mode and saving remain unverified. |

## Disc checks on 2027-01-01

Each of the 15 discs ran at least twice on the Vulkan release build at
`470b81b6`. The [title runner](title-run.md) used the raw profile, automatic
title settings, isolated saves, timed controller input and process audio
capture. The first pass allowed 60 seconds per game. Some games ran
concurrently. Fault addresses are the last logged instruction pointers
for access violations. The underlying causes remain unverified.

| Game | Title ID | Observed progress and limitations |
| --- | --- | --- |
| Animaniacs: The Great Edgar Hunt (Europe) | `494F0003` | Both runs showed the Warner Bros. logo and stopped at 14 seconds on an unknown `TexCoordIndex` value of `0x00030001`. |
| BloodRayne | `4D4A0001` | The intro showed a car on a dark street. The picture then went black. Controller polling continued through the 60- and 85-second runs. Neither recorded active audio. |
| Enclave | `5655000E` | Returned to firmware within two seconds on both launches. |
| Goblin Commander: Unleash the Horde | `4A410005` | Both launches stopped on an unknown transform state before the first capture. |
| Kao the Kangaroo: Round 2 (Europe) | `4A570003` | Reached **New game**. The character and plants appeared against a mostly empty blue background. Input changed the exit confirmation selection. Movement in the level remains unverified. Of six runs, one reached the 60-second limit, two faulted at `00037423` and three stopped on `KeBugCheck(0x0000000A)` after 7, 37 and 73 seconds. |
| KOF: Maximum Impact – Maniax | `534E0007` | Access violation at `002B0D84` on both launches. |
| The Legend of Spyro: A New Beginning | `5655004A` | Both runs logged an access violation at `003172F7`. The first stayed open with black captures until the time limit. The second exited after six seconds. |
| MotoGP | `54510008` | Access violation at `00024473` on both launches. |
| MotoGP: Ultimate Racing Technology 3 | `54510088` | Access violation at `00211C96` on both launches. |
| OutRun 2 | `53450036` | Access violation at `0019948B` on both launches. |
| Red Ninja: End of Honor | `56550027` | Both launches stopped on an XRef-only function call. |
| Second Sight | `434D0047` | The launcher returned to firmware twice. Starting the NTSC and PAL game executables directly produced access violations at `00270B38` and `00270FC8`, respectively. |
| Star Wars: The Clone Wars | `4C410004` | Access violation at `002D6436` on both launches. |
| Tim Burton's The Nightmare Before Christmas: Oogie's Revenge | `42560004` | All 40 captures across two 60-second runs were black. Neither run recorded controller polls or active audio. |
| Tony Hawk's Pro Skater 2x | `41560001` | Access violation at `0020D49F` on both launches. |

Separate runs with `CXBX_HLE_SKIP=D3D8` and `CXBX_NV2A_RASTER=1` did
not reach gameplay. Animaniacs showed distorted graphics before faulting
at `00166761`. Goblin Commander faulted at `00208A5A`. KOF and Red Ninja
repeated their earlier failures. OutRun 2 and The Nightmare Before Christmas
showed black frames throughout the 55-second checks.

### Follow-up with graphics, memory and audio changes

These are later results from a modified Vulkan release build based on
`470b81b6`. The table above describes the earlier build. Runs used isolated
saves, timed input and process audio. A black capture describes the game
window. The time limit alone says nothing about whether the game responded.

| Game | Observed progress and limitations |
| --- | --- |
| FIFA Street 2 (USA, `45410085`) | The [friendly match scenario](../../tools/fifa_street_2.example.toml) picked Home, started Brazil against England, paused and resumed play. The 194-second check recorded 150 seconds of active audio. Players, the ball and pitch were visible. Match completion, career progression and save recovery remain untested. |
| Animaniacs: The Great Edgar Hunt | Passed the packed texture state and physical memory copy. Reached name entry, saving, loading and animated characters against a mostly black background. The 310-second run recorded 140 seconds of active audio. |
| The Legend of Spyro: A New Beginning | Characters appeared against large color gradients. Input polling continued and audio was active for 151 of 165 seconds. The environment was missing. |
| Burnout Revenge | World Tour reached Traffic Attack. Speed and score changed during acceleration, but the road and vehicle were missing. Audio was active for 168 of 172 seconds. |
| Psychonauts | Passed the physical memory copy and sound filter calls. Audio was active for 88 of 100 seconds. All 33 window captures were black. |
| Alien Hominid (Europe) | Passed the graphics helper previously misidentified as an XACT reference count function. Most frames were black or showed only lettering. Audio was active for 77 of 92 seconds. |
| KOF: Maximum Impact – Maniax | Passed the original XACT fault. All 46 captures in 140 seconds were black with no active audio. |
| MotoGP: Ultimate Racing Technology 3, Tony Hawk's Pro Skater 2x, Marvel vs. Capcom 2 and Need for Speed Carbon | Passed the earlier faults but showed black frames through the 95-second checks. |
| Goblin Commander and OutRun 2 | Passed the earlier transform or gamma errors. Later access violations at `001EAF3A` and `000F3065`, respectively. |
| Red Ninja: End of Honor | Passed the XRef trap and streamed wave bank registration. Faulted in XACT at `0026A389`. |
| Grand Theft Auto III and Manhunt | Passed the physical memory faults. Later access violations at `001EC037` and `00291277`, respectively. |
| The Lord of the Rings: The Return of the King | Passed the gamma, sound headroom and shader size calls. Both editions still faulted in game code at `000F2B72` (Europe) and `000F2A12` (USA). |

### Library recheck on 2027-01-01

The final Vulkan release DLL (`44348ad014eb`, SHA-256 prefix) ran all 133
disc images, including regional variants and compilations. The checks used
isolated saves and timed controller input. Four discs launched directly
through `Doa1.xbe`, `DOA2.xbe`, `Forza.xbe` and `hsf.xbe`. The Forza game
executable identifies itself as `4D53006E`, while its launcher uses `584C8014`.

Of the 133 runs, 95 reached the time limit, 27 hit access violations,
10 returned to firmware and one triggered a kernel bug check. SSX 3 and
The House of the Dead III faulted during the pass but ran for 95 seconds
on repeat. MotoGP 2 reached a race and also faulted on a separate attempt.
Concurrent runs and different input schedules can change the outcome.

Across the final build checks, 32 discs showed a pause or in-game menu
and a return to play with timed input. These included FIFA Street 2, both
Metal Slug 3 discs, Blinx, Darkwatch and Silent Hill 2. This checks short
interactions only. For example, Silent Hill 2 moved from the sink into the
hallway without measurable audio in the controller test.

### Startup and controller recheck on 2027-01-01

Release DLL `2fd50df78633` (SHA-256 prefix) ran the same 133 disc images
with isolated saves and scripted controller input. The pass used the same
four direct game executables described above. Of the 133 launches, 112
reached the time limit, 18 recorded access violations, two returned to
firmware and one triggered a kernel bug check. A process could reach the
time limit while displaying only a black frame or a loading screen.

Timed input opened an in-game menu and returned to play on 46 discs in the
full pass. Targeted retries on the same build confirmed another 15, for
61 discs covering 58 title IDs. These included Enclave, BloodRayne,
Alien Hominid, Marvel vs. Capcom 2 and Tony Hawk's Underground 2.
Forza Motorsport rejected the default profile name on one attempt
and reached a race on another. Concurrent launches and menu timing
affected reproducibility.

The short checks did not cover full campaigns or sustained performance.
Silent Hill 2 and SSX 3 had no measurable audio during the controller
checks. Burnout Revenge drew the race HUD over a black scene. Fatal
Frame II reached the title menu but triggered a guest bug check when
starting a game.

## SDK title checks on 2026-12-31

The short [SDK checks](sdk-compatibility.md) counted controller polls.
Longer timed inputs reached gameplay on both the baseline and the updated
build. Each launch used isolated data and the raw graphics profile.

| Replay | Evidence during the updated runs |
| --- | --- |
| [Darkwatch](../../tools/darkwatch.example.toml) | A 120-second run showed the first-person HUD and weapon in the train. Presentation timing samples were missing on that run. A repeat passed the timing check with a maximum gap of 2.17 seconds and 89 seconds of active audio. |
| [Worms 3D](../../tools/worms_3d.example.toml) | A 144-second run reached an arena turn with a visible countdown. Audio was active for 134 seconds. The maximum presentation gap was 3.00 seconds. |

A separate startup survey grouped 91 local games by their linked XAPILIB
build. One title per build ran during development. Fifteen had a 40-second
limit. Burnout 2 and Van Helsing had a 60-second limit and were retested
at the end of that survey. Staying open establishes only process lifetime.

| Outcome | Titles and linked XAPILIB builds |
| --- | --- |
| Still running at 40 seconds with a visible frame | JSRF (4134), Burnout (4361), The Thing (4627), Blinx (4831), Baldur's Gate - Dark Alliance (4928), Big Mutha Truckers (5233), Disney's The Haunted Mansion (5455), Armed and Dangerous (5558), Arx Fatalis (5659), The Bard's Tale (5849) |
| Still running at 40 seconds with almost black captures | Black Stone - Magic & Steel (5028) |
| Returned to firmware within one second | Night Caster (4039), Barbarian (4432), Shenmue II (4721) |
| Guest access violation | Genma Onimusha (3911) at `0x00197705` and Burnout 2 - Point of Impact (5344) at `0x00217DA9` |
| Reached the copyright screen, then crashed | Van Helsing (5788) passed its second back-buffer query. The last survey run failed at `0x0015FD22` after 14 seconds. An earlier run failed at `0x001E4E86`. |

### Follow-up on the three startup crashes

The release build reproduced all three startup crashes before the fixes.
The follow-up used [isolated title runs](title-run.md), automatic profiles
and timed Start and A presses through 56 seconds. Burnout 2 and Genma
Onimusha each had ten screenshots. For Van Helsing, the visual evidence
comes from an earlier run during development. The last run used the audio
trace with screenshots disabled. None of these tests confirmed gameplay.

| Game | Change exercised | Observed limit |
| --- | --- | --- |
| Burnout 2 - Point of Impact | The native graphics and audio libraries share physical RAM. The profile places the prelinked traffic data at physical `0x02877000`. | Reached **Press START**. After Start, the captures showed a blue band on black. The game continued polling and submitting GPU commands through the 65-second test. |
| Genma Onimusha | Corrected the DSOUND 3936 listener and buffer hooks, enabled shared RAM and used the early flip queue with D3D8 3948. | The game processed all 30 input changes and continued submitting GPU commands through the 65-second test. All ten captures were effectively black. |
| Van Helsing | Added stream pause and pixel shader constant hooks for 5788. The profile keeps the texture surface alive until binding and preserves the original allocation for Xbox ADPCM locks. | The Paris cutscene was visible during development. The 70-second release run processed all 30 input changes and logged 172 buffer locks without another access violation. |

### Gameplay checks after startup

The [title runner](title-run.md) used the Vulkan release build, isolated
save data and timed input on the first controller. Genma ran for 79 seconds,
Burnout 2 for 131 and Van Helsing for 167. All three guests were still
running at their respective time limits. The observations below
come from native NV2A scanout dumps for Genma Onimusha and Burnout 2, and
from Vulkan presentation captures for Van Helsing.

| Game | What changed | What the captures showed |
| --- | --- | --- |
| Genma Onimusha | Image blits read pending color writes back into guest memory. The profile reports controller insertion. The DSOUND 3936 buffer mode hook acknowledges the call without applying the 3D mode. | Moving forward changed the camera view in the opening area. Start opened the pause menu and A resumed play. Large stray polygons obscured parts of the scene. |
| Burnout 2 - Point of Impact | A final 26-line HUD clip no longer limits the display to a narrow strip. The profile allocates downward below 63 MiB and places the prelinked traffic and course headers at `0x02877000` and `0x0381C000`. | After **Don't Save** > **Yes** > **Offensive Driving 101** > **Oncoming Traffic**, the speedometer rose from 0 to 71 mph and the transmission shifted into fourth gear. Pause and resume worked. Heavy striping obscured the car and road. |
| Van Helsing | The DSOUND 5788 table redirects buffer position and minimum and maximum distance. Vulkan presents the second back buffer when the game binds it. Previously the display stayed on the first buffer while the game continued drawing. | The Paris scene showed the HUD and a power glyph pickup message. Start opened the pause screen and a second press returned to gameplay. The game later showed the tutorial for checking doors and objects. The scene was very dark, the ground was partly missing and the pause menu was washed out. |

### Rendering follow-up

The same release configuration and capture methods were used for the
following checks. Each run ended at its time limit with the guest still
running. The results cover the opening scenes only.

- **Burnout 2 (138 seconds).** The game streams a car file across two
  allocations. CXBX now leaves room above the `0xE000`-byte header for the
  `0xF8000`-byte payload. The driving school car occupied `0x03086000` up to
  the start of track data at `0x0318C000`. The car, road and traffic stayed
  visible through the countdown, acceleration past 70 mph, pause and resume.
- **Genma Onimusha (95 seconds).** The profile now maps overflow allocations
  through the physical alias so that GPU addresses stay distinct. The
  opening forest, pause menu and next camera view rendered without the
  large stray polygons seen earlier.
- **Van Helsing (171 seconds).** CXBX now locates the D3D8 5788 texture and
  render state arrays used by inline setters. The Paris scene showed lit
  columns, a tiled floor and reflections. The pause menu labels were
  readable, and Start resumed gameplay. The coat still showed distorted
  colors in close-ups. The [5788 SDK checks](sdk-compatibility.md) also
  cover multisample mode and viewport calculations.

## Disc checks on 2026-12-31

Each of the 27 discs ran twice on the Vulkan release build at `cac65a53`
with isolated data, automatic title profiles and timed controller input.
The first pass allowed 60 seconds per disc. Some guests ran concurrently.
The table reports the last guest instruction address logged for each access
violation. The cause of each fault remains unverified.

| Game | Title ID | Observed progress and limitations |
| --- | --- | --- |
| Alien Hominid (Europe) | `5A440004` | Stopped on an XRef-only function call. |
| Blood Omen 2 | `45530006` | Returned to firmware before the menu. |
| Burnout Revenge | `45410076` | Access violation at `000517AF`. |
| Call of Duty 3 | `4156005D` | Access violation at `003EF1C1`. |
| Dead or Alive 3 | `54430001` | Access violation at `001B0E0B`. |
| Fatal Frame II: Crimson Butterfly – Director's Cut | `5443000A` | Access violation at `00110B77`. |
| FIFA Street 2 | `45410085` | Stopped on an unknown transform state. |
| Grand Theft Auto III | `5454000E` | Access violation at `0009AEB1`. |
| Guilty Gear Isuka (Japan) | `41570001` | Reached Arcade combat. Sol and Millia moved and exchanged hits. Process audio was active for 108 of 110 seconds. |
| Gunvalkyrie | `5345000B` | Stayed on the Smilebit screen. The last logged input change was at 14.5 seconds in an 85-second run with no active audio. |
| Jade Empire | `4D53006D` | Access violation at `002D00B5`. |
| Jade Empire bonus disc | `4D530085` | Returned to firmware. The included demos were tested separately. |
| Knights of the Temple: Infernal Crusade | `544D0007` | All 26 window captures were black in 78 seconds. No controller polls or active audio were recorded. |
| Knights of the Temple II | `544D0013` | Access violation at `0014C0E2`. |
| Legacy of Kain: Defiance | `4553000F` | Access violation at `0001F600`. |
| The Lord of the Rings: The Return of the King (Europe) | `4541003E` | Access violations at `00131C09` and `00131BF2` on separate launches. |
| Marvel Nemesis: Rise of the Imperfects | `4541038A` | Showed the loading logo and faulted at `001D3072`. The second process exited with `C0000409` after the same fault. |
| Marvel vs. Capcom 2 | `43430007` | Access violation at `001E3287`. |
| Metal Slug 3 (USA, Japan) | `534E0002` | Reached Mission 1, advanced to the beach and scored 1,200. Continue and soldier selection led back into the mission. Process audio was active for 100 of 110 seconds. |
| Metal Slug 5 | `534E0008` | The logo rendered, then the picture broke up. A timer remained over a mostly white screen. Process audio was active for 63 of 78 seconds. |
| Micro Machines | `4947001C` | Access violation at `001B03B8`. |
| Need for Speed: Carbon | `4541009E` | Access violation at `003963EE`. |
| SpongeBob SquarePants: The Movie | `54510027` | Access violation at `001756B4`. |
| Phantasy Star Online Episode I & II | `4D53004A` | Access violation at `00321CCA`. |
| Psychonauts | `4D4A0012` | Access violation at `001C58EE`. |
| Silent Hill 4: The Room | `4B4E001F` | Reached difficulty selection with a corrupted title graphic, then faulted at `00175755`. |
| Tony Hawk's Underground 2 | `4156003C` | Produced brief audio with black frames, then faulted at `0010EEB0`. |

Launching the Jade Empire bonus demos directly gave different results.
The Forza Motorsport trial (`4D53006E`) reached lap one at Laguna Seca.
Holding the right trigger accelerated the car to 60 mph. The MechAssault 2
demo (`4D5380CA`) produced brief audio and faulted at `0007D7A7`.

## Release checks on 2026-12-30

These Vulkan runs used isolated save data, timed controller input and
screenshots. Several guests ran concurrently. The results describe the
furthest observed scene and do not establish frame rates or completion.
The [arena scenarios](../../tools/arena_games.example.toml) exercise
controller enumeration in Kakuto Chojin and controller polling in Whacked!
Review the screenshots alongside the automatic presentation and audio checks.

| Game | Title ID | Observed progress and limitations |
| --- | --- | --- |
| Burnout | `41430006` | Reached lap one, paused and resumed. A longer run showed the car accelerating and the checkpoint timer changing. |
| Darkwatch | `43430016` | Reached the first-person tutorial. The pistol fired and the camera moved up to the door. The camera tutorial remained on screen. |
| FIFA 07 | `454100A6` | Reached a match with players, pitch and HUD visible. Process audio recorded no active seconds. |
| Hunter - The Reckoning | `56550007` | Reached the HUD, but close-up geometry obscured the scene. |
| Kakuto Chojin | `4D53000C` | Reached Stage 1 and exchanged hits. Both health bars and the timer were visible. |
| LEGO Star Wars II - The Original Trilogy | `4C41001F` | Entered the cantina and opened the purchase menu. |
| Mortal Kombat - Shaolin Monks | `4D570029` | Start opened character selection. Subsequent captures went black. |
| Otogi - Myth of Demons | `46530002` | Accepted input at the save prompt, then exited with an access violation. |
| Pitfall - The Lost Expedition | `41560018` | Reached the opening fight in the burning arena. |
| SNK vs. Capcom - SVC Chaos | `534E0001` | Reached combat and exchanged attacks. |
| Spawn - Armageddon | `4E4D000C` | Reached the street with a visible HUD and character movement. |
| Street Fighter Anniversary Collection | `4343000F` | Opening `hsf.xbe` directly reached Round 1. The separate `sf33rd.xbe` launch failed. |
| Tak - The Great Juju Challenge | `545100F4` | Moved and jumped along the forest path. |
| Tak 2 - The Staff of Dreams | `5451008B` | Reached the jump and attack prompts in the tutorial. |
| Whacked! | `4D530027` | Reached the arena with character movement, attacks and a visible score display. |

## Library retest on 2026-12-30

The second release pass used fresh game data and repeated selected runs with
keyboard input or recorded controller polls. Some timed inputs missed menus
when multiple guests shared the host. A restart check compared files before
and after a successful guest read. These checks cover settings and profile
data as well as saves, so they cannot establish campaign recovery.

| Game | Title ID | Observed progress and limitations |
| --- | --- | --- |
| Arx Fatalis | `44430002` | Press Y to generate a character, then Start. The prison rendered with a health bar and spell controls. |
| Black | `45410083` | Reached the first mission, fired the pistol and saw the ammunition counter drop from 15 to 11. Process audio was active for 372 seconds of a 395-second run. |
| Crash Nitro Kart | `5655001F` | Selected a single-player race and held A to accelerate. The kart collected fruit and reached a ramp on lap one. |
| Disney's The Haunted Mansion | `544D000D` | New Game opened slot selection and confirmation. A rendered game world remains unverified. |
| Gunmetal | `52410008` | A save space warning blocked further progress. |
| Hot Wheels - Stunt Track Challenge | `54510089` | Confirmed a profile name and accelerated past 140 on the timed stunt course. The road appeared very dark. |
| Malice | `4253000A` | One launch exited with an access violation. A second reached subtitled video with green and black frames. |
| Sonic Riders | `53450087` | Reached the countdown and raced with a changing position and lap timer. |
| Teenage Mutant Ninja Turtles | `4B4E001B` | The game polled the controller and produced audio. The picture stayed black apart from lines. |
| Worms 3D | `5345002A` | The [controller sequence](../../tools/worms_3d.example.toml) reached the arena and showed movement, the jet pack and the turn display. |
| XIII | `55530009` | The loading animation continued for the rest of the 92-second test. No controller polls or active audio were recorded. |

## Progress checks on 2026-12-29

Shadow the Hedgehog started Westopolis in fourteen of fourteen launches:
six isolated 50-second starts and eight 18-second starts that shared the
host with a running Forza Motorsport guest. No startup fault occurred in
this sample, so the earlier intermittent loading failure remains unproven
rather than fixed. In a live keyboard session the game accepted movement,
jumping, ring collection, damage, death and respawn, the Doom's Eye event,
pause and resume, the story-route map and quitting to the menu. Story Mode
→ New wrote `Save.dat` (8,052 bytes) and `SaveMeta.xbx` under
`U:\53450086\25575D9B5D04`. A new guest read the save back byte for byte,
asked to load the game data and continued from it. The intro movie could
not be skipped on a first viewing but yielded to Start on the second;
cutscenes unlock their skip option once viewed, so this is game behaviour
rather than a timing fault. Reaching the goal, the results screen and later
stages remain unverified, because blind scripted play did not reach them.

A report that the creatures looked unshaded was traced through the whole
character path. Shadow and the Black Arms creatures draw through the same
fixed-function chain: a lit vertex colour modulates the base texture, and
a second stage adds a 64×64 normal-indexed environment map scaled by the
texture factor. No pixel shader takes part. A frame probe showed the
backend sampling that environment map on Shadow, so the creatures' plain
look follows the game's own low-resolution textures and vertex lighting
rather than a dropped stage. The output has not been compared with real
hardware. The probe did expose a renderer defect: once a pixel shader was
cleared, its texture modes could leak into later fixed-function draws and
scale a stage's texel by leftover bump terms. Fixed-function draws now
ignore those modes, and the `host-vulkan-bump` GPU test fails without the
change.

The same captures exposed a second gap. Westopolis submits effect
geometry through `D3DDevice::BeginPush`/`EndPush`: one triangle strip per
call in an object-space FVF (position, colour, one optional texcoord).
More than 12,000 such calls in a 340-second run, about 70 per frame once
playback starts, were dropped, because the inline path accepted only
pretransformed `XYZRHW` vertices and the raw NV2A decoder has no array
state for them. A capture that recoloured those vertices showed what they
draw: a gradient ribbon from the camera to Shadow under a fire ring, and a
screen-wide glow. On the previous path the ribbon was absent. Inline
pushes with an object-space FVF now take `DrawVerticesUP`, which
transforms them like any other fixed-function draw, and the
`vsh.inline_object_fvf` check of the `d3d_vsh_texture` conformance probe
fails without the change. This output has not been compared with hardware
either.

Two 360-second Vulkan runs of the [Westopolis
route](../../tools/shadow_westopolis.example.toml) used the same 95 inputs
and captured all 34 scheduled frames. Changing a palette used to recolour
the outgoing texture immediately. The renderer now waits for the next
texture binding or draw and keeps each stage's palette separate. Across
presentations 8,700 to 10,200 the median draw count stayed at 388 per
frame. Median texture uploads fell from 568 to zero and median GPU time
fell from 3.08 ms to 0.24 ms on the test machine. The `d3d_palette` probe
also checks that two stages can read different colours from the same
index texture.

The XDK 5849 sound hooks now apply source positions, distance limits and
listener settings. Westopolis logged panning in both directions and up to
46.14 dB of distance attenuation. The mixer honours PCM and Xbox ADPCM
loop regions, including a one-time lead-in. The `ds_tone` probe measured
93.7 Hz for a 93.75 Hz loop inside an ADPCM bank. The game's 48 kHz stereo
capture had 342 active seconds and no capture discontinuities. Mixer
underrun counts were unavailable. Startup still reports unsupported swath
width and DXT1 noise settings. Their visual impact remains unverified.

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

## SDL audio checks on 2026-12-30

The [Dark Alliance tavern run](../../tools/dark_alliance.example.toml)
recorded 156 active seconds out of 165. In
[Dark Alliance II](../../tools/dark_alliance_ii.example.toml), the opening
movies recorded 49 out of 60 and The Trade Way recorded 53 out of 61.
On the 48 kHz WASAPI endpoint, the movie and tavern runs reported 960
queued frames (20 ms) at each one-second sample.

The [two-title check](../../tools/av_regression.example.toml) passed
WhiteOut with 78 active seconds out of 90. Big Mutha Truckers failed
the two-second quiet limit on both builds. With native DSOUND, the
longest quiet stretch during presentation was four seconds on the
baseline and five with the revised mixer. Both runs had low levels
between 41 and 50 seconds into the capture. The revised build reported no
SDL underruns during the run. The cause of the low levels remains open.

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
