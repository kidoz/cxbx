# Compare title runs and choose a regression probe

[How-to guides](README.md)

Run these commands from the repository root with Python 3.15 and a local
`tools/config.toml`. Use trusted XBEs only. Guest code runs with your Windows
permissions. The launcher job controls lifetime. The scenario runner gives
each attempt temporary title data, but the XBE directory remains accessible
to the guest. Keep plans, SDK paths, images, traces and results local.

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
  log line. Missing checkpoints fail. A run without requested checkpoints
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
more than 256 state changes prevents recording export. Limit analog noise
and shorten the route if it exceeds the replay buffer.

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

### Check sound

Build the trusted `ds_tone` probe and run the [audio plan](../../tools/audio_regression.example.toml)
with a working Windows playback device. The example uses
`audio_source = "process"` to isolate the runner and its children. The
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
For gameplay, choose limits from known good runs. For example,
`audio = { min_active_seconds = 8, max_peak_db = -1.0, max_underruns = 0 }`
checks activity in one-second windows, peak headroom in dBFS and complete
audio trace counts. Each check is optional. Using only `max_underruns`
avoids loopback and cannot establish audible output. Unavailable capture,
emulator fallback to silent buffers or an incomplete trace makes the
corresponding check inconclusive. A working recording of unexpected
silence fails the active sound and tone checks.

## Inspect progress across attempts

Build the five trusted probes in `tools/regression.example.toml`. Each runs
three times. The checks cover controller replay, thread references, an
NV2A triangle and quad, D3D8 clear and swap readback, and DirectSound
stream completion and flush callbacks. The graphics checks require a
Vulkan presenter. Use the separate audio plan to verify audible output.

```powershell
uv run python tools/xtest/xtest.py build xinput_state kernel_thread_reference nv2a_demo d3d_clear_present ds_stream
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

The dashboard separates guest startup and visible samples. Use checkpoints
or a manual review goal for menus and gameplay. With file tracing enabled,
the dashboard reports successful reads and writes on the guest user-data
drive. These counts include metadata. Verify the save contents after reload
before claiming that saving works. With HLE draw logging enabled, follow
**Inspect draws** to the first refused draw, review hint or captured texture
when available. See [Inspect an HLE frame](diagnose-title.md#inspect-an-hle-frame).

## Check changes before committing

The [regression gate](../../tools/regression_gate.py) builds the current
checkout, then runs the input translation and NV2A transform host tests.
Use repeated `--test` options to choose different Meson host tests. Set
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

### Find the first failing revision

Keep the runner, probe binaries, plan and baseline fixed outside the
checkout being bisected. Use an isolated, clean worktree for the search
and trusted revisions with the same build configuration. In PowerShell,
start from the current checkout with the plan and baseline set as above.
Set `$bad` and `$good` to revisions verified with that check.

```powershell
$gate = (Resolve-Path tools/regression_gate.py).Path
$python = uv run python -c "import sys; print(sys.executable)"
git worktree add --detach ../cxbx-search $bad
Set-Location ../cxbx-search
meson setup build-min --cross-file cross/i686-windows-clang.ini --buildtype debugoptimized
git bisect start $bad $good
git bisect run $python $gate --bisect --build-dir build-min
git bisect log
git bisect reset
```

Each revision gets its own results directory inside the build tree. The
gate returns 0 for passing checks, 1 for a failing host test or a consistent
guest regression, and 125 for missing tests, broken builds, mixed repeats
or inconclusive evidence. Skipped revisions can leave several candidates.
Reproduce the difference at the reported revision and its parent.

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

## Run a local nightly comparison

Keep a trusted reference build with its matching `Cxbx.dll` in a separate
directory. Build the candidate and its process loopback helper. Build the
six probes once with the configured nxdk and XDK tools so both emulators
receive identical guest binaries.

```powershell
uv run python tools/xtest/xtest.py build xinput_state kernel_thread_reference nv2a_demo d3d_clear_present ds_stream ds_tone
if ($LASTEXITCODE -ne 0) { throw 'Probe build failed' }
$run = Join-Path $env:LOCALAPPDATA ("Cxbx/nightly/" + (Get-Date -Format yyyyMMdd-HHmmss))
uv run python tools/nightly_regression.py --exe build/src/cxbx/cxbx.exe --reference D:/reference/cxbx.exe --games D:/private/games.toml --baseline D:/private/reviewed/batch.json --out $run
```

The local command runs once. It accepts `CXBX_NIGHTLY_REFERENCE`,
`CXBX_NIGHTLY_GAMES` and `CXBX_NIGHTLY_BASELINE` as defaults for the three
corresponding paths. Use a new output directory each time. Open
`summary.md` there to reach each dashboard or setup log.

The five shared scenarios run three times on each build. If the reference
is missing or fails, the candidate still gets standalone functional checks.
The two live tone checks run independently. Silent host playback leaves
sound quality inconclusive even when stream callbacks pass.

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
