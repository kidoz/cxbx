# Compare title runs and choose a regression probe

[How-to guides](README.md)

Run these commands from the repository root with Python 3.15 and a local
`tools/config.toml`. Use trusted XBEs only. Guest code runs with your Windows
permissions. The launcher job controls lifetime. The scenario runner gives
each attempt temporary title data, but the XBE directory remains accessible
to the guest. Keep plans, SDK paths, images, traces and results local.

For a game fix, start with the [impact report](#choose-games-and-probes).
Capture the broken scene and at least one working game that exercises
the same subsystem. [Check both builds](#check-an-emulation-fix-in-one-session)
with the same inputs. Add a [focused regression test](#keep-a-fast-test-for-the-shared-behavior)
before accepting the fix. For intermittent results, [check repeatability](#check-repeatability)
before starting a [revision search](#find-the-first-failing-revision).

## Retest a small part of a plan

Use `--list` to see scenario names, repeat counts and the sum of the guest
deadlines. It reads the plan alone. Probes can exit early, and startup and
analysis take additional time. Use `--dry-run` for preflight checks with
the selected binaries and baseline.

```powershell
uv run python tools/compatibility.py tools/game_regression.example.toml --list
uv run python tools/compatibility.py tools/game_regression.example.toml --list --only soul-calibur-2 --only arx-fatalis
```

The six-game example schedules 18 attempts in 55 minutes 15 seconds.
The two selected games schedule six attempts in 9 minutes 15 seconds.
Choose a control that exercises the affected subsystem. These two names
illustrate the time calculation.

For a render target change, build the two probes in the
[shared plan](../../tools/regression.example.toml). Replace the example
baseline path with a reviewed batch from the same plan.

```powershell
uv run python tools/compatibility.py tools/regression.example.toml --only d3d-render-to-texture --only d3d-rt-copyrects --baseline path/to/batch.json
```

Each `--only` takes an exact name. The runner keeps plan order and all
repeats. A full baseline or controller recording batch can supply the
selected scenarios. Only names explicitly omitted from this plan are
ignored. A typo, an unexpected baseline name or a missing selected attempt
stops the run before launch. With `--fix-target`, select both the failing
scenario and a passing control.

The dashboard and `omitted_scenarios` in the batch identify skipped coverage.
A focused pass covers the selected scenarios alone. Remove all `--only`
arguments to check the full plan before accepting the change.

## Run a repeatable scenario

The [example plan](../../tools/compatibility.example.toml) exercises
directory enumeration, duplicate file handles and timed controller input.
It requires the nxdk and XDK probes in the plan to be built. With the
[probe toolchains](../../tests/suite/README.md) configured, run

```powershell
uv run python tools/xtest/xtest.py build fileio_directory xinput_state
uv run python tools/compatibility.py tools/compatibility.example.toml --dry-run
uv run python tools/compatibility.py tools/compatibility.example.toml
```

If MSYS2 make lives outside `/usr/bin/make`, set `CXBX_MSYS2_MAKE` to
the full Windows path of its executable before building. Use the same probe
binaries for both emulator builds. Rebuilding a guest can change its hash.

Copy the example into a local plan and set each `xbe` relative to the plan.
Each `[[scenario]]` has a unique name. Use `repeat` for serial attempts,
`seconds` for the deadline, `shots` for screenshots, `profile` for a runner
preset and `no_title_profile = true` to suppress automatic title defaults.
Use `env` for explicit CXBX string options. The inherited environment still
applies. Keep diagnostic overrides and scene setup identical.

- Choose `expect` from `deadline`, `clean exit` and `reboot`. A probe can
  finish its checks and request a reboot. Require its passing result line.
- Specify ordered literal `checkpoints` that distinguish progress, one per
  log line. Missing checkpoints fail. A deadline before an expected probe
  starts leaves the result inconclusive. An explicit guest crash still
  fails. A run without requested checkpoints
  only records an observation. A matching startup says nothing about later
  gameplay.
- A deadline can discard the end of a buffered log. If a visible milestone
  has no matching line, rerun both builds with `CXBX_LOG_UNBUFFERED = "1"`
  in the scenario's `env` table. Keep this option out of performance runs.
- For a repeatable NV2A scene, `crc_range = [20, 40]` records scanout
  checksums and compares frames 20 through 40 inclusive. All 21 frame
  numbers must be present. Extra frames outside the range stay in the log
  and do not affect CRC comparison. Draw counts still use the full run.
  Leave `CXBX_NV2A_CRC` out of `env` when using this option. Without a range,
  the comparator checks every recorded CRC. Verify the selected frames
  contain the intended scene. Two matching black frames can hide a failure.
- Each `input` row starts with increasing milliseconds and a button mask,
  optionally followed by eight analog button values and four signed stick
  axes. For example, `[[0, 0], [800, 16], [950, 0]]` taps Start. The runner
  checks that the runtime activated the sequence. Use later checkpoints
  to confirm the intended effect. Timing is relative to input initialization.
- Use `poll_input` for HLE XInput tests that need repeatable reads.
  The first column is the zero-based index of a connected port-zero
  `XInputGetState` read. Start at zero and use increasing indices.
  For example, `poll_input = [[0, 4, 255], [2, 0]]` holds the first state
  for two reads and releases it on the third. The runner checks each logged
  transition. An incomplete sequence is inconclusive. Use one input mode
  per scenario. Raw USB polling and the rest of the guest still run on
  their own clocks.
- For timing, use `performance = true`, a fixed scene, a fixed duration,
  at least three repeats and no screenshots or diagnostic dumps. This enables
  `CXBX_FRAME_PROFILE` on the instrumented D3D Swap path. Each log record
  averages 128 swaps. The tool reports the median and nearest-rank p95 of
  those window averages, including replay, CPU draw and apply costs. A budget
  requires at least three windows per attempt on the same host. Paths without
  these records yield an inconclusive timing result.

## Compare startup costs

Use the same trusted XBE, input sequence, graphics options and deadline on
both builds. Keep each executable beside its own runtime. Run this command
twice per build, changing the executable and output directory for the second
build. Let each run finish before starting another workload.

```powershell
uv run python tools/run_title.py path/to/default.xbe --exe build-min/src/cxbx/cxbx.exe --isolated-data --frame-profile --seconds 16 --shots 1 --out runs/after
```

Open each run's `summary.json`. Check the outcome, screenshot and number
of frame intervals first. Compare `frame_profile.median_ms` and
`frame_profile.p95_ms` across similar scenes. Use the sum of
`process_profile.user_ms` and `process_profile.kernel_ms` for total guest
CPU time and `process_profile.peak_working_set_bytes` for peak resident
memory. A run with zero `gpu_samples` has no GPU timing measurement.
Keep early exits separate from full-length runs.

## Protect a gameplay scene

The [fighting game plan](../../tools/fighting_games.example.toml) exercises
long matches in Bloody Roar Extreme and Capcom Fighting Evolution. Copy
it beside your local games directory and adjust the XBE paths. Inspect
the screenshots to confirm the round and opponent transitions. The input
checkpoints confirm delivery of controller events, and the presentation
check detects stalls. Neither establishes the match result. Use the
[frame report](../reference/title-run.md#frame-performance) to investigate
slow intervals. Run one title at a time for performance comparisons.

Copy the [six-game plan](../../tools/game_regression.example.toml) into
a private directory and point each `xbe` at a trusted local installation.
The runner checks the eight-digit `title_id` before launch. The plan pairs
two fighting games with WhiteOut, Underground, Soul Calibur 2 and Arx Fatalis.
The timed inputs are starting points from exploratory sessions. The sample
present numbers and timing limits need local calibration. Check the
`review_goal` on all three consecutive attempts before keeping a baseline.
Matching input markers alone cannot establish gameplay progress.

Run the separate [Big Mutha Truckers startup check](../../tools/truckers_startup.example.toml)
with the same runner. Check that the buildings and road appear upright
before Start. Inspect the later interior and road scenes for missing detail
in dark areas. This exploratory scenario leaves the six reviewed nightly
titles unchanged.

For a reproducible route, play through it once with keyboard input or a
controller and record successful port-zero HLE reads. For example, run

```powershell
uv run python tools/run_title.py path/to/default.xbe --exe path/to/cxbx.exe --seconds 180 --shots 0 --isolated-data --env CXBX_KEYBOARD_PAD=1 --record-pad --visual-frame 300 --visual-frame 900
```

The six-game plan also sets `record_pad = true` to save the states the
guest actually read during each timed attempt. Use the dashboard link
to select a recording from an attempt that reached the intended scene.
In the local plan, replace both `record_pad` and the entire `input` array with
`controller = "recordings/race/controller.toml"` pointing to the generated
file relative to your plan. Replace the timed checkpoints with ordered
markers from the replay, such as `"poll input injection active"` followed
by an independent guest progress message if one is available. The runner
checks each replay transition against its recorded poll and compares the
returned digital buttons, analog pressures and stick axes. This catches
incorrect values even if every poll index matches. Recording a timed run
cannot recover a button press that fell between two reads. Missing input or
more than 1,024 states including the initial state prevents recording export.
The runner omits trailing zero controls when necessary to fit the 16 KiB
replay buffer. If the sequence still exceeds that buffer, reduce analog
noise or shorten the route. Use matching runner and emulator versions for
recordings longer than 256 states.

To continue a fight yourself, copy the [Soul Calibur 2 Arcade plan](../../tools/soul_calibur_arcade.example.toml)
beside the original, set the local XBE path, increase `seconds` to 600
and add `CXBX_INPUT_RELEASE_AFTER_POLL = "1"` inside the existing `env`
table. Leave keyboard input enabled. After poll 6,775, check whether
the game is paused before pressing Start. Opponents and fight lengths
vary. Use a separate run without [live input](../reference/title-run.md)
for automated comparisons.

To test Extra Arcade, start each run with a fresh writable copy of a
title data root that contains the Arcade unlock under `UDATA`. The
[Extra Arcade recording](../../tools/soul_calibur_extra.controller.toml)
selects Talim and sends 155 states through poll 3,353. Run from the
repository root with your own paths.

```powershell
uv run python tools/run_title.py path/to/Default.xbe --exe path/to/cxbx.exe --data-root path/to/unlocked-copy --controller tools/soul_calibur_extra.controller.toml --env CXBX_KEYBOARD_PAD=1 --seconds 100 --shots 16 --frame-profile --audio-source process --audio-min-active-seconds 60 --audio-min-present-seconds 45
```

Check the character select and fight screenshots, `summary.json` and
the printed audio diagnostics. Opponents vary even with identical input.
An exit status of 2 flags a failed controller check. The audio thresholds
produce diagnostics and are evaluated separately. For a silent control
run, use `--env CXBX_APU_MUTE=1 --audio-levels` and omit both minimums.

For a repeatable combat workload, use the
[Practice recording](../../tools/soul_calibur_practice.controller.toml)
with the same starting save. It selects Talim and Raphael, moves one stage
above Random and leaves both fighters idle. Use a fresh copy for each run.

```powershell
uv run python tools/run_title.py path/to/Default.xbe --exe path/to/cxbx.exe --data-root path/to/unlocked-copy --controller tools/soul_calibur_practice.controller.toml --env CXBX_KEYBOARD_PAD=1 --frame-profile --seconds 107 --shots 16 --visual-frame 1750 --visual-frame 4200 --visual-frame 4450 --visual-frame 4700 --visual-frame 4950
uv run python tools/frame_profile.py path/to/run --frames 4000 4999
```

Confirm both fighters, the wooden platform and the large clock mechanism
in the background. Check that the practice damage counter stays at zero.
Increase the duration on slower hosts if the profile ends before frame
4,999. Compare wall times over the same scene. Batching can change the
draw count even when the guest sends identical input.

For a shorter iteration, the [quick Practice recording](../../tools/soul_calibur_quick_practice.controller.toml)
reduces menu pauses. Use it for **both** builds, restoring the same starting
save to the same scratch path each time. Keep the two run folders separate.

```powershell
uv run python tools/run_title.py path/to/Default.xbe --exe path/to/cxbx.exe --data-root path/to/unlocked-copy --controller tools/soul_calibur_quick_practice.controller.toml --env CXBX_KEYBOARD_PAD=1 --frame-profile --seconds 74 --shots 16 --visual-frame 1750 --visual-frame 2800 --visual-frame 3450
uv run python tools/compare_runs.py path/to/before path/to/after --frames 2650 3649 --max-slowdown 5
```

With `--frames`, the timing section uses individual Vulkan intervals in
the inclusive range. FPS divides the interval count by total wall time.
The optional slowdown budget checks the median and 95th percentile and
requires at least 384 intervals on the same host. A gap in the range,
a reset or a malformed record invalidates the measurement. Other checks
still cover the whole run. An animation shift can trigger a visual
difference even when timing improves. Review the saved frames and verify
the scene before interpreting the numbers.

To check for intermittent missing textures, use the quick Practice command
above with consecutive captures. Replace its three `--visual-frame` options
with `@frames` and define the arguments in PowerShell first.

```powershell
$frames = foreach ($number in 2800..2847) { '--visual-frame'; "$number" }
```

In the saved presenter frames, watch the boards between the fighters and
the edges of their clothing. A missing board can expose the machinery
underneath for a single frame. Compare that frame with both neighbors.
The gears and idle poses move normally, so a change in the frame checksum
alone cannot identify this problem.

For the [waterfront recording](../../tools/soul_calibur_waterfront.controller.toml),
use the same save and replace the quick Practice controller path. Change
the capture range to `2843..2906`. Look behind Talim as she approaches
Cassandra. The black and white rectangles should be gone. Check that the
blue trail and hit sparks remain and that the total reaches 49. Allow a
few frames of variation in attack timing.

For an attack check, use the [combo recording](../../tools/soul_calibur_combo.controller.toml)
in the same command with `--seconds 128` and capture frames 5,630 and
5,650 instead. It appends 14 transitions after the idle benchmark.
Check the on-screen total in Attack Data. The verified run showed 23
damage at frame 5,630 and 49 at 5,650. This requires visual review.

When a run samples multiple screenshots, open `shots.html` in the
dashboard's Evidence column to review them in order. The timestamps
measure time since launch. Open an image at full size to check fighter
visibility, effects and on-screen results. A missing sample reduces
the number of available images. A screenshot cannot establish what
happened between samples.

```powershell
uv run python tools/compatibility.py path/to/plan.toml --exe path/to/before/cxbx.exe --dry-run
uv run python tools/compatibility.py path/to/plan.toml --exe path/to/before/cxbx.exe --dashboard
uv run python tools/compatibility.py path/to/plan.toml --exe path/to/after/cxbx.exe --baseline path/to/batch.json --dashboard
```

Inspect the baseline before the last command. Choose `visual_frames` at
recognizable points such as the starting grid and a later speedometer
reading. A pass covers the configured checks only. Discard a baseline
that shows menus instead of the goal, even if every repeat agrees.
Keep the reviewed batch together with its BMPs. Never replace the baseline
automatically after a difference.

Use 1 to 64 increasing, zero-based Vulkan present numbers. These count
successful presents, including startup. NV2A scanout CRCs use a separate
counter. The presenter saves the main target or visible upload region
before desktop composition. The comparison checks dimensions, source and
exact RGB bytes, ignoring alpha. It reports the first changed present
and affected cells on an 8 by 8 grid with origin at the top left.
Missing or modified files, solid references and inconsistent baseline
repeats are inconclusive. A solid candidate replacing a detailed reference
is a difference. Animation timing can also change the pixels. Inspect
the images before attributing a difference to an emulation bug. Run
performance checks separately because readback can stall the renderer.

### Allow measured rendering variation

Start with exact comparisons. If repeated runs of a reviewed scene differ
slightly, set `visual_tolerance = [2, 4]` in that scenario and collect a fresh
baseline. With these example limits, a pixel counts as an outlier if any
RGB channel changes by more than two levels. Five or more outlier pixels
fail the frame. The report shows the outlier count and maximum channel
change. For matching dimensions, source and solid status, `bounds_xyxy`
encloses the changed pixels above the channel threshold, including the left
and top edges and excluding the right and bottom edges. Exact comparisons
use a zero threshold. Tile locations still include all exact differences. A changed
source, changed dimensions or a newly solid frame always counts as a
difference. Keep exact comparisons for deterministic probes.

### Detect stalls and slowdowns

The six-game plan uses `present = { max_gap_seconds = 30, max_slowdown_percent = 20 }`.
Adjust either limit per title. These example values are provisional. A
guest crash or unexpected exit fails the scenario even when it prevents a
later input recording or image from being saved.

The Vulkan presenter counts successful frames from both the main render
target and uploaded scanouts. It reports the first three frames and then
samples at intervals of at least 500 ms. The longest gap includes pauses
between samples. At the deadline the check allows for the last half-second
of unreported frames. A gap above the configured limit fails the check.
Investigate loading screens and static menus before diagnosing a hang.
A guest can also present the same image continuously while logic stalls.
Keep independent checkpoints and visible scene checks.

The slowdown limit compares mean milliseconds between presents on the
same host after the first frame. It needs at least three seconds between
the first and last sample. Missing samples or an incompatible timing host
make the comparison inconclusive. Use a separate run without readback
for precise performance profiling.

### Catch dark frames

Add `visual_min_mean_rgb = [25, 30, 20]` alongside
`visual_frames = [380, 600, 1200]` to set a floor for each capture.
Each integer must be between 1 and 255. The runner averages all visible
red, green and blue bytes, discards the fractional part and ignores
alpha. A frame below its floor fails the scenario. The attempt records
`mean_rgb` in capture order and lists failing frame numbers in `dim_frames`.
A missing or invalid capture remains inconclusive.

Calibrate these floors on repeated runs. The
[two-title example](../../tools/av_regression.example.toml) uses broad limits
because timed input can reach different scenes at a given frame. A single
mean can miss a missing object or a local shadow. Keep inspecting the
captures and use pixel comparisons for deterministic scenes.

### Check sound

Build the trusted `ds_tone` probe and run the [audio plan](../../tools/audio_regression.example.toml)
with a working Windows playback device. The example uses
`audio_source = "process"` to record the guest directly. The runner
identifies the child by launcher PID and executable name. Rebuild
`ds_tone` and the helper together. With `audio_prime = true` the probe
waits in isolated title storage for the recorder to receive a second of
PCM without a packet gap over 100 ms. The recorder discards that startup
silence and sends a readiness signal through the runner. The helper has
16 seconds to start and the guest waits at most 18 seconds. The summary
must show `log.capture_ready` before a run can pass. Standalone runs
retain the 2.5-second startup delay. A
capture missing more than half a second of PCM after attachment is
inconclusive. For other titles this mode can miss startup audio. The
[Windows process loopback API](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/)
requires Windows build 20348 or later. Meson builds
`tests/host/process_loopback.exe` under the emulator build directory
when the SDK provides the activation header. The helper sends stereo
48 kHz PCM to the runner. The plan saves measurements without the waveform.
On older systems use `audio_source = "endpoint"`, the default. Endpoint
loopback includes other applications. There is no automatic switch between
sources. Collect a new baseline when changing sources.

```powershell
uv run python tools/compatibility.py tools/audio_regression.example.toml --dashboard
```

The plan checks the order, frequency, volume and stereo balance of known
tones. The reference sine also checks estimated harmonic distortion on
the louder channel using harmonics two through five below Nyquist.
The example limit is 3 percent. Each of the probe's three finite stream
packets may drain the queue once. Review underrun counts with the trace.
The first 32 drains in capture order appear in `trace.audio_gaps` with a
stream generation, capture tick and microseconds until the next submission
to that stream. A null delay means no paired refill was observed. A drain
can occur at the end of a clip even while another stream remains audible.
Check process audio levels alongside these counts.
For gameplay, choose limits from known good runs. For example,
`audio = { min_active_seconds = 8, max_peak_db = -1.0, max_underruns = 0 }`
checks activity in one-second windows, peak headroom in dBFS and complete
audio trace counts. Each check is optional. Using only `max_underruns`
avoids loopback and cannot establish audible output. Unavailable capture,
emulator fallback to silent buffers or an incomplete trace makes the
corresponding check inconclusive. A working recording of unexpected
silence fails the active sound and tone checks.

### Check process audio during presentation

Copy the [two-title example](../../tools/av_regression.example.toml) and
set the XBE paths to your trusted local installations. Run the copy with
`uv run python tools/compatibility.py path/to/av.toml --dashboard`.
It captures three frames per title for inspection. Timed input can reach
different scenes across runs.

Use `audio_source = "process"` and `audio = { min_present_seconds = 10 }`
to require ten complete one-second windows that each contain a presentation
progress sample and process audio at or above -60 dBFS RMS. The windows
can be nonconsecutive. This is a smoke test for simultaneous activity.
It can miss short interruptions, repeated images and lip-sync errors.
To catch longer interruptions, keep the minimum and add
`max_quiet_present_seconds = 2` inside the same audio table. After the
first active window, three consecutive quiet seconds with presentation
progress will fail this example. A window without a progress sample
breaks the streak. Check presentation stalls separately.

Use `trace = "audio"` to record queue events without the other channels
of the sound preset. Compare [the run evidence](../reference/title-run.md)
with the audio trace before treating an empty stream queue as an audible
gap. A finite stream
can drain normally after its last packet.

## Inspect progress across attempts

Build the 24 trusted probes in `tools/regression.example.toml`. Each runs
three times. The checks cover controller reconnection, thread references,
event reuse, NV2A register and vertex program behavior, D3D8 readback,
filtering, texture swizzling, independent mip levels, blending, depth,
stencil, render targets, copies, vertex and pixel shaders and state block
restoration. DirectSound checks cover playback,
submix routing, notifications and stream callbacks. The graphics checks
require a Vulkan presenter. Use the separate tone plan for audible output.

```powershell
uv run python tools/xtest/xtest.py build xinput_state kernel_thread_reference kernel_thread nv2a_demo nv2a_vp nv2a_pgraph_bind d3d_clear_present d3d_texture d3d_vsh_translated ds_stream ds_status ds_mixin_buffer ds_notify nv2a_filter d3d_tex_swizzle d3d_blend_op d3d_depth d3d_stencil_state d3d_render_to_texture d3d_rt_copyrects d3d_pixel_shader d3d_state_block d3d_blend_constant nv2a_stencil
uv run python tools/compatibility.py tools/regression.example.toml --diagnose --dashboard
uv run python tools/compatibility.py tools/regression.example.toml --report-against path/to/batch.json
```

`--diagnose` writes a local `diagnosis.json` beside each summary. It uses
the recorded evidence and the scenario XBE. Set tracing options in the plan
to capture additional events. `--dashboard` includes diagnosis and writes
`dashboard.html` beside `batch.json`. Open the page locally, filter by status
or checkpoint, and follow the log line numbers to the first divergence.
Check each repeat in a mixed scenario. A fixed attempt only covers the
requested checkpoints. Keep the whole directory together for relative links.

`--report-against` writes a dashboard and a `change` field per scenario in
`batch.json`. It can compare several reproducible functional failures
and working controls in one batch. A passing scenario that now fails a
required check is marked regressed. Recovery of a failing checkpoint is
marked improved. A pixel difference without an independent failure is
marked changed for review. Inconsistent candidate results are mixed.
Mixed passing and failing baseline attempts are rejected. Keep using
`--baseline` for the strict gate and `--fix-target` when only one named
failure is allowed.

The dashboard reports the first observed frame difference across the
compared CRCs, draw counts and selected presents. The scenario summary
keeps the earliest such frame across attempts. For a changed capture,
open **Compare images** to view the baseline and candidate side by side.
Orange marks pixels above the channel tolerance. If the dimensions differ,
inspect the originals separately. A sparse capture only establishes the
first *sampled* difference. To narrow the interval, capture consecutive
presents around it on both builds with the same replay and settings.

The dashboard separates guest startup and visible samples. Use checkpoints
or a manual review goal for menus and gameplay. With file tracing enabled,
the dashboard reports successful reads and writes on the guest user-data
drive. These counts include metadata. Verify the save contents after reload
before claiming that saving works. With HLE draw logging enabled, follow
**Inspect draws** to the first refused draw, review hint or captured texture
when available. See [Inspect an HLE frame](diagnose-title.md#inspect-an-hle-frame).

## Group failures across games

Pass one or more saved batches to the offline report. Replace the example
paths with local ones. Capture with `--dashboard` or `--diagnose` for file,
kernel and draw evidence.

```powershell
uv run python tools/triage_batch.py first/batch.json second/batch.json
uv run python tools/triage_batch.py first/batch.json second/batch.json --json
```

Look first for a signal shared by several titles. A signal seen on successful
runs too may be routine, such as an optional file open. The same exception
code can have several causes. Follow the example summary and compare the
image and fault location. The JSON includes the last checkpoint, first
missing checkpoint, input replay issue and file observations when available.

The report groups repeated attempts by scenario, executable hashes, host
and recorded settings. Use the [short Shadow plan](../../tools/shadow_startup.example.toml)
with `--swap-input --dashboard` to investigate flaky startup separately
from the longer Westopolis run. Keep both successes and failures. The
command returns 0 for a readable report and 2 for invalid evidence. Use the
batch runner's exit code for regression checks.

## Check an ordered sequence of scenes

Inspect the saved presenter images and choose stable details in a menu or HUD.
For example, sample two pixels from a reviewed frame. Coordinates start at
the top left. The tool reads the verified BMP and prints a TOML sample list.

```powershell
uv run python tools/check_scenes.py path/to/run --sample 2 --point 32 240 --point 320 240
uv run python tools/check_scenes.py tools/clear_mask.reference.toml path/to/run
```

Set `scene_checks` in a scenario to the reference file relative to the plan.
Include the matching `title_id` and request `visual_frames` in each inclusive
frame interval. Each `[[scene]]` needs a unique name and one or more
`[x, y, 0xRRGGBB]` samples. All samples must match on the same present,
within the optional per-channel `delta` (default 0). The next scene must
match a later present. Standalone exit codes are 0 for a match, 1 for a
sampled difference and 2 for missing or invalid evidence. The integrated
check also retains the ordinary controller, checkpoint and capture checks.

For the [Underground reference](../../tools/nfs_underground.reference.toml),
copy that file beside your local [game plan](../../tools/game_regression.example.toml).
In the Underground scenario set `scene_checks = "nfs_underground.reference.toml"`
and replace the visual frame selection with the following line.

```toml
visual_frames = [1500, 1550, 1600, 1650, 1700, 1750, 1800, 1850, 1900, 1950, 2000, 2050, 2100, 2150, 2200, 2250, 2300, 2400, 2600, 2800, 2900, 3000, 3200, 3400, 3600]
```

Check the automatic transmission option and then the race HUD. The edge
of the rotating map arrow changed with steering, so this reference samples
its interior. Recheck new samples on an independent run. A static HUD can
remain visible when the car has stopped.

For [Soul Calibur 2](../../tools/soul_calibur_menu.reference.toml), use
`scene_checks = "soul_calibur_menu.reference.toml"` beside a local copy of
the reference. Sample every 300 presents from 1,500 to 6,300 on a long
enough run. A match confirms the Mode Select heading and button labels.
Require a separate checkpoint for a fight or a stage transition.

## Compare a clear with Xbox hardware

Build the guest probes with the [suite toolchain](../../tests/suite/README.md).
Replace the launcher path in these commands with the build under test.

```powershell
uv run python tools/xtest/xtest.py build nv2a_clear_mask save_reload
uv run python tools/compatibility.py tools/clear_mask.example.toml --exe path/to/cxbx.exe --dashboard
```

The [reference](../../tools/clear_mask.reference.toml) records five interior
RGB samples from a pinned [Xbox hardware capture](https://github.com/abaire/nxdk_pgraph_tests_golden_results/blob/91ff0b66d25e571989e6ef43ada23cb128653aec/results/Clear/C00000000_Depth_n.png).
The [original test](https://github.com/abaire/nxdk_pgraph_tests/blob/main/src/tests/clear_tests.cpp)
draws geometry and clears color, depth and stencil. Our probe checks only
the shared color operation with fragment color writes disabled. It adds
a border to catch an incorrect clear rectangle. The samples exclude the
border, alpha and hardware text overlay. No download is required.

## Verify a save across two launches

```powershell
uv run python tools/save_reload.py tools/save_reload.example.toml --exe path/to/cxbx.exe
```

The [paired plan](../../tools/save_reload.example.toml) runs the same XBE once
as `save` and once as `reload`. The two launches share a new private data
directory. A failed save stops the pair. Inspect `persistence.json` and
the two batch reports. The runner requires matching binaries, both sets of
checkpoints and a confirmed read of a file written on the user data drive.
It ignores save metadata, icons and reads after a write during reload.
Exit 1 indicates a failed scenario and 2 indicates incomplete evidence or
a runner error. The directory retains the private data for diagnosis.

The [Soul Calibur 2 save and reload plan](../../tools/soul_calibur_save_reload.example.toml)
uses the opening controller sequence to create a save. Set both XBE
paths to the same copy of the game. The second launch starts with that
data. Check `bytes_by_path` for both `sc2_0.dat` and `sc2_1.dat`.
Each transfer should cover 16,384 bytes. The level 2 file trace can
wait up to two seconds on a pending operation's file handle to observe
completion, so keep it off during timing comparisons.

For a game, supply separate controller routes and a reload checkpoint that
distinguishes the restored value from a default profile. A scene reference
can verify the changed display. The probe verifies an exact four-byte value.
File traffic alone cannot prove restoration of a career or campaign.

## Check changes before committing

The [regression gate](../../tools/regression_gate.py) builds the current
checkout and selects Meson host tests from changed native source paths.
It includes staged, unstaged and untracked files in a local run. The hook
uses the staged diff. Both keep input translation and NV2A transform as
controls. D3D8 and NV2A edits select related graphics tests together.
Audio, input and kernel changes select their corresponding host tests.
Build changes and unmapped native files select all ordinary host tests.
GPU, UI and performance suites remain separate. See `tests.json` in the
gate results directory for the exact selection.

Use repeated `--test` options to override selection. Bisect uses a fixed
selection across revisions, defaulting to the two controls. Set
both the plan and the reviewed baseline to include guest comparisons.

```powershell
$env:CXBX_GATE_BUILD = "build-min"
$env:CXBX_GATE_PLAN = (Resolve-Path path/to/plan.toml).Path
$env:CXBX_GATE_BASELINE = (Resolve-Path path/to/batch.json).Path
uv run python tools/regression_gate.py
```

The [optional pre-commit hook](../../tools/hooks/pre-commit) runs this
command with `--pre-commit`. Use `git -c core.hooksPath=tools/hooks commit`
for one commit if you have no other hooks. For persistent use, inspect
`git config --get core.hooksPath` and existing hooks first. With no existing
hook configuration, use `git config --local core.hooksPath tools/hooks` and
undo it with `git config --local --unset core.hooksPath`. On Unix the hook
file needs execute permission. The hook rejects unstaged tracked edits
because Meson builds from the working directory. Untracked files remain
visible. In a new shell the default is host checks only unless the two
guest variables are set again.

### Choose games and probes

Run `uv run python tools/regression_gate.py --impact` to preview the
recommendations without building anything. Add `--pre-commit` for the
staged changes. Normal gate runs also write `impact.json`.

A change to NV2A prioritizes the games configured for raw rasterization.
D3D8 changes prioritize games that use the high-level path. Both include
the other graphics probes and retain the other games as controls. Common
code and build changes cover every scenario. The priorities use the
default title profiles. Adjust the selection when a private plan overrides
them. The report never launches a game.

### Find the first failing revision

Use trusted commits with the same build configuration. Set `$good` and
`$bad` to an ancestor and a descendant. Keep the runner, plan, reviewed
batch and guest binaries in the original checkout or another fixed
location. Choose a new output directory with room for a build per revision.

```powershell
$search = Join-Path $env:LOCALAPPDATA ("Cxbx/bisect/" + (Get-Date -Format yyyyMMdd-HHmmss))
uv run python tools/bisect_regression.py --good $good --bad $bad --out $search --test host-vsh-recompiler
```

For a guest comparison, pass `--plan $env:CXBX_GATE_PLAN --baseline
$env:CXBX_GATE_BASELINE`. You can combine this with repeated `--test`
options. The search uses a detached worktree and runs the same gate twice
at each revision. It requires two good passes and the same failure twice
at the bad endpoint. An unbuildable revision, a different failure or
mixed repeats cause a skip. The standalone gate's `--bisect` mode uses
[Git's skip code 125](https://git-scm.com/docs/git-bisect).

Check `bisect.json` for revision IDs, trial folders, the first failing
commit, the first observed differing frame when available and suggested
subsystems. These are clues for diagnosis. Inspect the corresponding logs
and images. A successful search returns 0. An ambiguous search or invalid
endpoint returns 2 and leaves the culprit unset.

## Compare gameplay frame times across titles

Copy the [frame timing plan](../../tools/frame_times.example.toml) beside
your local `games` directory and adjust the XBE paths. It runs each of two
titles twice for 100 seconds per build. Use the same host and power
settings and close other GPU workloads when possible. Keep the logs beside
the summaries. Leave enough time between the last input and the deadline to cover startup.

### Replay by swap

Use this mode with HLE XInput games that keep presenting frames during
startup. The swapchain counts successful presentations, including video
overlays. Repeated controller reads cannot advance the sequence.
Both builds must support `CXBX_INPUT_SWAP_SEQUENCE`.

```powershell
uv run python tools/compatibility.py path/to/frame_times.toml --swap-input --exe path/to/before/cxbx.exe --out results/before
uv run python tools/compatibility.py path/to/frame_times.toml --swap-input --exe path/to/after/cxbx.exe --out results/after
uv run python tools/compare_frame_times.py path/to/before/batch.json path/to/after/batch.json --frame-range 2700 3700 --max-slowdown 10
```

Use the printed batch paths. The runner rounds milliseconds to the nearest
60 Hz presentation, starting at zero on the first port-zero read. A 30 Hz
movie takes twice as long to reach the same count. Two changes cannot
share a swap. A skipped or late read, missing transition or different pad
value makes replay inconclusive. The `timed input injection active`
checkpoint in the plan changes automatically for each replay mode.

The example selects Training in Bloody Roar Extreme, with Yugo facing
Shina at Asian Gate. Check the stage and fighters in the screenshots
before comparing frames 2700 through 3700. The route relies on the
presentation count during the opening movie.

To check pixels with the same inputs, copy the plan, remove
`performance = true` and add a list such as
`visual_frames = [2700, 2910, 3200, 3400]` to the scenario. Run both builds
with `--swap-input` again. Keep these batches separate from timing runs
because reading back frames changes the workload.

### Check arcade game progression

Copy the [arcade plan](../../tools/arcade_progress.example.toml), set both
XBE paths and run the same `--swap-input` command. Inspect the screenshots
from each attempt. Metal Slug 3 should reach Mission 1 with Marco.
King of Fighters 2002 should reach the first fight after team and order
selection. The opposing team can change even when every input matches.

For a late press, the batch reports the requested swap, the observed
swap and the controller poll. When the game skipped reads, move the press
and release together outside the reported interval and rerun both builds.
If a run ended before the last change, increase the deadline instead.
Frame comparisons require the same first controller read presentation
when either run records it.

### Compare games that present a raw framebuffer

Use the [scanout timing plan](../../tools/scanout_times.example.toml) with
the same two `--swap-input` commands above. Adjust both XBE paths and use
the same client size and display scaling on each build. Compare the
resulting batches with `--frame-range 550 900` for raw copy costs. The
counters matched across repeats in this window. WhiteOut plays its
opening movie here. Different images can have identical copy costs.

For Samurai Shodown V, `--frame-range 1600 2300` also covers the
opening dialogue. WhiteOut can reach different Quick Race menus during
this later interval with the same inputs. Use it for diagnosis and check
the screenshots before drawing conclusions about rendering performance.

A controller transition during a loading screen can arrive late. Treat an
incomplete replay as inconclusive. Keep the two builds on the same input
schedule when adjusting a transition. A raw framebuffer can change while
draw counts stay at zero. Inspect saved images as well as the resolution
and upload counters.

### Replay by controller read

For games with consistent polling, record one timed attempt per title and
reuse the same recording batch on both builds. Inspect the screenshots
before selecting a recording. The runner checks the XBE, input schedule and
returned states. It rejects a missed press even if the run reached its deadline.

```powershell
uv run python tools/compatibility.py path/to/frame_times.toml --record-input --exe path/to/before/cxbx.exe --out results/input
uv run python tools/compatibility.py path/to/frame_times.toml --replay-input path/to/input/batch.json --exe path/to/before/cxbx.exe --out results/before
uv run python tools/compatibility.py path/to/frame_times.toml --replay-input path/to/input/batch.json --exe path/to/after/cxbx.exe --out results/after
```

### Check comparability and slow frames

`--frame-range FIRST LAST` includes both presentation numbers, starting
at 1. It requires verified replay. The report compares each attempt with
the first baseline attempt for that title. Check `workload` for the number
of frames with equal draw counts, uploads, uploaded bytes, readbacks and
raw scanout dimensions, and the first difference. When counts diverge, a requested slowdown check
returns 2 and retains the JSON diagnostics. Matching counts cannot guarantee
identical geometry or game state. Check screenshots and shader costs too.
An optimization that removes uploads can trigger this check even with
identical pixels. Compare the saved frames and draw counts separately
and report the change in uploads alongside any timing observations.
The `cost_medians` section includes uploads, bytes, submissions and the
[2D texture counters](../reference/title-run.md) as medians of attempt
averages. A missing measurement in any attempt leaves its median null.

For timed runs omit the replay flags and `--frame-range`. The comparison
selects intervals ending after 45 seconds and through 80 seconds from
the first presentation. Change the window with `--start` and `--end` in
seconds. This mode does not check frame-by-frame workload agreement.

The JSON report includes each attempt's costs, frame count and GPU sample
count. Check `worst` for the slowest frame in the window, its costs and the
line in `run.log`. A single stall can shift the mean without moving p95.
`slowest_percent` covers the slowest 1% of intervals, rounded up. It lists
up to five examples with log lines and the shader of the longest transform.
For matching replay windows, `recurring_frames` identifies examples above
p99 that appear in every attempt on both builds. A workload mismatch makes
this field `null`. Compare the average costs of the slowest intervals with
the full window. CPU draw time includes
vertex work, and GPU execution can overlap CPU waits. The
`cost_medians` table summarizes average draw counts, completion waits,
GPU time, CPU draw time and vertex transform time across attempts.
Missing measurements appear as `null`. The slowdown check compares
the median of the attempt means and the median of the 95th percentiles for
each title. The 99th percentile is informational. Omit `--max-slowdown` to
report changes without enforcing a limit. The example uses 10 percent.
Choose a threshold based on repeated measurements on your host.

Exit code 0 means the comparison completed within any requested limit.
Code 1 flags a slowdown over the limit on either measured statistic.
Code 2 means the evidence is inconclusive, including failed attempts,
different hosts or inputs, incomplete timing records or fewer than
`--min-frames` intervals in the requested window (default 300).

## Check a new build

The runner prints the path to `batch.json`. Substitute your own paths below.
The first command compares attempts with the same scenario and repeat index.
Add `--max-slowdown 10` to a plan containing performance scenarios to flag
increases over 10 percent in either frame-time statistic.

```powershell
uv run python tools/compatibility.py tools/compatibility.example.toml --baseline path/to/batch.json --exe path/to/cxbx.exe
uv run python tools/compare_runs.py path/to/old-run path/to/new-run
uv run python tools/analyze_hang.py path/to/new-run --limit 5
```

Each attempt keeps its runner transcript, summary and log. The comparator
accepts run directories or summary files. It checks hashes and settings,
ordered progress, exit evidence, exception-code counts and aligned CRCs and
draw counts. Inspect the first changed frame with the
[capture comparison tools](compare-nv2a-captures.md). A representative shot
provides context. Image equality requires a separate golden check.

For a scene that starts a few presents earlier or later, capture extra
candidate frames around each reference. For example, compare reference
frames `[300, 900]` with `[298, 299, 300, 301, 302, 898, 899, 900, 901, 902]`
using `compare_runs.py old-run new-run --visual-window 2`. The comparator
requires an ordered, distinct match for every reference within two presents.
It minimizes the sum of absolute offsets, reports the pairs in `visual_matches`
and still checks source, dimensions and pixel tolerance. Missing requested
captures make the result inconclusive. Keep the default exact comparison
for deterministic scenes and inspect the extra frames for transient glitches.

Exit 0 means the observations matched or every requested scenario passed.
Exit 1 reports a difference or failed expectation. Exit 2 reports missing
evidence, incompatible inputs, or a setup error. For a known repeatable
comparison, `compare_runs.py --bisect` returns 125 for inconclusive or
unreadable inputs. Review the baseline before using a difference as a
regression predicate. Legacy summaries retain their original uncertainty
even if a sibling log supplies a batch exit.

## Check an emulation fix in one session

Keep the old launcher and its matching DLL together in a separate directory.
Use a configured [Meson build](build.md) for the candidate. Prepare a local
plan with the failing scenario and a previously working scene in another
game. Choose a control with a distinct Xbox title ID. A focused guest probe
can serve as the failing scenario. Include a relevant host test and repeat
`--test` for additional tests.

For example, to test a viewport fix, build `nv2a_paddle` and adapt the plan
below. Replace the paths and select a frame interval known to contain the
control scene on both builds. Confirm the old build fails the paddle check
for the reason under investigation. A passing baseline needs the ordinary
comparison workflow instead.

```toml
[[scenario]]
name = "paddle"
xbe = "path/to/probe/default.xbe"
profile = "nv2a"
repeat = 2
seconds = 10
expect = "reboot"
checkpoints = ["CHK nv2a_paddle.contact", "#result nv2a_paddle verdict=PASS"]

[[scenario]]
name = "second-game"
xbe = "path/to/game/default.xbe"
profile = "nv2a"
repeat = 2
seconds = 20
expect = "deadline"
checkpoints = ["NVCRC| frame=20 ", "NVCRC| frame=40 "]
crc_range = [20, 40]
```

```powershell
uv run python tools/check_emulation_fix.py path/to/plan.toml --before path/to/old/cxbx.exe --build-dir $buildDir --test host-nv2a-pgraph-transform-state --target paddle --control second-game
```

The command builds the candidate, requires an explicit pass for each selected
test, and runs the plan on both builds. A skipped test cannot count as a
pass. Each target attempt must fail on the old build and recover on the
candidate. Every other scenario must pass on both builds and match its own
baseline. If the baseline cannot establish these conditions, the command
stops before running the candidate.

The printed directory contains `meson.log`, `before/batch.json` and
`after/batch.json` for completed runs. Exit 0 means the checks passed.
Exit 1 reports a test failure or regression. Exit 2 reports a setup problem
or inconclusive evidence. Keep these records local. Report the test name,
game, scene, renderer, repeat count and observed results in the pull request.
Hosted CI runs host and automation tests. The game comparison runs locally
with trusted images.

## Check repeatability

Build the 25 probes listed below and use a single build throughout.

```powershell
$checks = Join-Path $env:LOCALAPPDATA ("Cxbx/stability/" + (Get-Date -Format yyyyMMdd-HHmmss))
uv run python tools/check_stability.py --exe build/src/cxbx/cxbx.exe --out $checks
```

The default ten rounds run each scenario once per round, including live
sound. Each passing probe must match its golden trace and the original
launcher, DLL and XBE hashes. The first complete passing round becomes the
reference for subsequent comparisons. Every round remains in `stability.md`
with a dashboard link. A failure or difference returns 1. Incomplete
evidence returns 2 if there were no failures. A later pass never clears
an earlier issue.

To investigate short recordings, inspect `audio.capture_diagnostic` in
`summary.json`. Compare the first packet delay, the longest packet gap
and its start time, the longest interval between reader polls and any
discontinuities. The helper requests the Windows Audio scheduling class
and reports whether registration succeeded in `mmcss`. The time spent
waiting for continuous packets appears separately as `prime_ms`.

## Run a local nightly comparison

Keep a trusted reference build with its matching `Cxbx.dll` in a separate
directory. Build the candidate and its process loopback helper. Build the
25 probes once with the configured nxdk and XDK tools so both emulators
receive identical guest binaries.

```powershell
uv run python tools/xtest/xtest.py build xinput_state kernel_thread_reference kernel_thread nv2a_demo nv2a_vp nv2a_pgraph_bind d3d_clear_present d3d_texture d3d_vsh_translated ds_stream ds_status ds_mixin_buffer ds_notify nv2a_filter d3d_tex_swizzle d3d_blend_op d3d_depth d3d_stencil_state d3d_render_to_texture d3d_rt_copyrects d3d_pixel_shader d3d_state_block d3d_blend_constant nv2a_stencil ds_tone
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
$run = Join-Path $env:LOCALAPPDATA ("Cxbx/nightly/" + (Get-Date -Format yyyyMMdd-HHmmss))
uv run python tools/nightly_regression.py --exe build/src/cxbx/cxbx.exe --reference D:/reference/cxbx.exe --games D:/private/games.toml --baseline D:/private/reviewed/batch.json --out $run
```

The local command runs once. It accepts `CXBX_NIGHTLY_REFERENCE`,
`CXBX_NIGHTLY_GAMES` and `CXBX_NIGHTLY_BASELINE` as defaults for the three
corresponding paths. Use a new output directory each time. Open
`summary.md` there to reach each dashboard or setup log.

The 24 shared scenarios run three times on each build. If the reference
is missing or fails, the candidate still gets standalone functional checks.
The two live tone checks run independently. Silent host playback leaves
sound quality inconclusive even when stream callbacks pass.

Validate the private plan and reviewed batch without starting a game.

```powershell
uv run python tools/nightly_regression.py --check-games --games D:/private/games.toml --baseline D:/private/reviewed/batch.json
```

The 18 attempts must share one host and launcher/DLL pair. Each summary
must match the title ID, executable hash, replay and scene goal for the
corresponding game. Review the scene visually before accepting a baseline.

For games, start with the six names and title IDs in the
[game plan](../../tools/game_regression.example.toml). Replace timed inputs
and recording flags with reviewed controller files, update the checkpoints,
and calibrate visual frames and both timing limits. Save three passing
replays per title with `compatibility.py --dashboard`. Inspect the stated
gameplay goal on every attempt before selecting that batch as the baseline.
Keep the entire batch directory, including its frame files. The nightly
command checks all 18 saved attempts before launching the first game.
It never promotes a candidate to a baseline.

Exit 0 means every check passed. Exit 1 means a check failed, even if
another check lacked evidence. Exit 2 means setup or evidence was incomplete.
Omitting the private plan or its baseline keeps the game check inconclusive.
Keep local reports private and retain reviewed references separately.

## Compare against a saved baseline

Put the failing scene and at least one known-good scene in the **same plan**.
Choose a control that uses the changed subsystem differently. For example,
when a game supplies a pre-scaled transform matrix, protect a second game
that relies on the viewport registers for scaling. Include a programmable
draw if the change also touches shared transform constants.

1. Give the failing scenario a name such as `menu-to-race`. Require a
   checkpoint after the known failure, such as a draw unique to the race.
   Give each control its own checkpoints. Repeat each scene at least twice
   to expose inconsistent results.
2. Record the old build. Expect exit 1. Inspect the logs to confirm the same
   failure on every target attempt and a pass on every control attempt.
3. Keep the plan, XBEs, input and host settings fixed. Use the printed
   baseline path with the candidate build.

```powershell
uv run python tools/compatibility.py path/to/plan.toml --exe path/to/old/cxbx.exe
uv run python tools/compatibility.py path/to/plan.toml --exe path/to/new/cxbx.exe --baseline path/to/batch.json --fix-target menu-to-race
```

`--fix-target` accepts one functional scenario with explicit checkpoints.
Every attempt must now reach them in order and meet its exit expectation.
The target may produce different frames as it advances. Its
`comparison.verdict` becomes `fixed` and its status becomes `pass`. Every
control must still pass and match its own baseline repeat. One changed
control frame can fail the batch even when the target is fixed. Keep timing
budgets on separate passing performance scenarios.

Review the changed scene before using the successful batch as the next
baseline. Omit `--fix-target` for subsequent comparisons so the recovered
scene gets the same protection. A checkpoint proves only the observed
progress. For visual errors, check the affected pixels or a frame capture.

### Keep a fast test for the shared behavior

For the viewport example, the host test checks that two matrix conventions
land on the same pixel. The guest probes check rendered colors through
fixed-function, vertex-program and clip-space paths. Run these with a
configured [build](build.md) and [probe toolchain](../../tests/suite/README.md).

```powershell
meson test -C $buildDir host-nv2a-pgraph-transform-state host-nv2a-raster --print-errorlogs
uv run python tools/xtest/xtest.py run --emulator cxbx --probe nv2a_fixed --probe nv2a_vp --probe nv2a_transform --probe nv2a_paddle
```

The `nv2a_paddle` probe replays four ticks of a paddle rally with scripted
movement. It checks guest back-buffer pixels at the serve, contact and
return, including whether the old ball position cleared. It covers the
fixed-function transform and rasterizer. It does not check physical input
or presentation on the host screen.

For each new fix, reduce the failure to the smallest reproducible operation
and test both behaviors. Prefer a hardware reference where available.
[Xbox PGRAPH tests](https://github.com/abaire/nxdk_pgraph_tests) publish
hardware results for graphics comparisons. [PSP autotests](https://github.com/hrydgard/pspautotests)
illustrate how to pair input sequences with expected guest output. A matching
emulator baseline alone cannot establish hardware accuracy.

## Investigate a stalled run

The runner records `thread_sample` after a presentation stall or a missed
exit deadline. Open `threads.txt` from the dashboard when available.
The [MSVC thread-name notification](https://learn.microsoft.com/en-us/visualstudio/debugger/tips-for-debugging-threads)
uses exception code `406D1388`. Comparisons ignore variations in that
notification count. The raw counts, guest exit status and fatal messages
remain in each summary.

The hang report lists consecutive runs of the same polling line, counts across
interruptions, the last logged progress, and file operations grouped by observed
handles. It tracks up to 8,192 distinct poll prefixes of 512 bytes and reports
overflow. Add `--samples path/to/samples.txt` for saved `tools/sampler.py`
output. Repetition and sampled waits are leads. Check the responsible thread
and whether frame submission progressed.

## Rank API demand and inspect one title

```powershell
uv run python tools/xbe_coverage.py --out tools/run/imports.json kernel path/to/images
uv run python tools/oovpa/xbe_api_usage.py path/to/default.xbe --kernel
uv run python tools/xbe_coverage.py hle path/to/default.xbe --scan --log path/to/run.log
```

The kernel report deduplicates loose XBEs and root disc executables by
SHA-256. It lists static imports and matching local probe binaries. Check
missing, unreadable and older builds before assigning priority. A listed
import can remain unused. Confirm a relevant operation in a trace.

For HLE, add `--sdk-map` with the [xdklib map](../../tools/oovpa/README.md)
output from that exact image. Add `--section XPP` or another section to
count direct branches with optional Capstone. For a temporary environment
use `uv run --with capstone python tools/xbe_coverage.py hle path/to/default.xbe --section XPP`.
Inspect both runtime hooks and misses across passes. Byte scans show at
most eight candidates per signature and omit XRef constraints. Check the
native path, ABI and observed calls before authoring a new signature.

## Start a small XDK probe

For a no-argument function returning a scalar, select the matching SDK
and a sample that links the needed libraries. For example, preview a
default video-flags check with

```powershell
uv run python tools/xdkaudit/sample_probe.py Input/Gamepad/gamepad.vcproj --xdk-root path/to/XDK --name display_flags --function XGetVideoFlags --expected 0 --test-id 0xFFFF0971 --library xapilib.lib --library xboxkrnl.lib
```

Review the selected configuration and independently establish the expected
value. Add `--write` to create a new probe with the shared XDK build recipe.
The generator reads linker dependencies and writes an independent check.
It does not translate sample source or set up devices. Extend the generated
probe for APIs needing initialization, assets or parameters. Run the new
probe through xtest, inspect its trace and review the result before creating
a golden.

## Measure rasterization and texture uploads

Use the [render benchmark](../../tests/host/render_benchmark.py) on a Windows
host with a native i686 build, a Vulkan GPU with timestamp queries, and the
[nxdk probe toolchain](../../tests/suite/README.md). Set `$build` to the Meson
build directory. Close other GPU workloads and use the same display refresh
rate, build options and driver for each comparison.

```powershell
meson compile -C $build
uv run python tests/host/render_benchmark.py --build $build --runs 5
```

For paired runs, add `--baseline $baseline`. That directory must contain
`cxbx.exe`, `Cxbx.dll` and `host_vulkan_renderer_test.exe` built against
the baseline sources with the same benchmark scenario. The script alternates
the execution order. It retains the probe, logs and `results.json` in the
printed directory. Check the adapter, build hashes and sample spread before
interpreting the medians.

To isolate display pacing on a single build, use `--compare-mailbox`
in place of `--baseline`. The script alternates FIFO and mailbox, records
each mode's environment overrides and checks the effective mode in every
device-ready log line. It stops if the surface falls back to FIFO. Compare
the frame wait, wall and GPU times together. A shorter wait can reflect
frames being replaced before display, even if GPU work stays constant.

- The guest measures triangle submission through push-buffer completion.
  Each case warms up for four draws, times 96 draws with the guest performance
  counter, then checks pixels. The two cases use a flat triangle and a
  covering triangle clipped to 160 ? 100 pixels. Startup is excluded.
- The Vulkan host test rebinds one 128 ? 128 texture 64 times per frame.
  Frames 5 through 34 must each record 63 hits, one 65,536-byte upload,
  64 draws and one submission. The final pixel must match the last update.
  The reported values are per-run frame medians in microseconds. Fence wait
  includes swapchain synchronization and can reflect display pacing.
  The reported GPU time comes from completed timestamp queries. Compare
  `frame_draw_us` to assess CPU draw recording costs. Profiling waits for
  completion within the frame. Use a separate unprofiled title run to
  assess overlap between guest execution and presentation.

A failed pixel check, missing timing data or unexpected counters stop the
run. The script leaves timing thresholds to the caller. Use a matching title
recording to assess effects on gameplay.
