# Title-run evidence

[Reference](README.md)

`tools/run_title.py` writes `summary.json` beside each `run.log`. It records:

- exact XBE, emulator, profile, and explicit environment overrides;
- guest startup and termination outcome;
- client-area screenshot metrics and capture source;
- the automatically selected representative screenshot;
- exception, fatal, and warning counts;
- `NVCRC|` records and per-frame `NVDRAW|` counts;
- whether the live NV2A overlay produced visible pixels.

New schema 1 summaries additionally record the XBE, launcher and adjacent
runtime DLL hashes, a host identifier, checkout revision and tracked dirty
state, selected effective CXBX options, scenario settings, ordered checkpoints
and 128-swap timing windows when enabled. Checkout state describes the
workspace at launch. Binary hashes identify the actual files selected.

Pass `--controller PATH` to play a TOML file containing only `poll_input`,
such as the `controller.toml` written by `--record-pad`. The runner rejects
competing injected input, records delivered states and checks the poll
indices and values. An incomplete or different replay records
`replay_error` and exits with status 2. A matching replay verifies input
delivery only. Use screenshots or checkpoints to verify game progress.

With `CXBX_INPUT_POLL_SEQUENCE`, the last state normally stays active.
Set `CXBX_INPUT_RELEASE_AFTER_POLL=1` to deliver it once and resume host
input on the next successful port-zero read. Timed and swap sequences
are unaffected. The summary records the final poll as `log.input_release`.
The runner checks the returned states through that poll and labels a
successful handoff `observed`. Live play excludes the run from baseline
comparisons. If later live input fills the recorder, `live_pad_overflow`
allows verification of the completed prefix. The full recording still
has `pad_overflow` and cannot be exported.

`--isolated-data` starts with a fresh temporary save and cache directory.
`--data-root PATH` reuses a writable directory across launches and records
its resolved path in `settings.data_root`. The two options are mutually
exclusive. A matching path does not guarantee identical save contents.
When `CXBX_D3D_DUMP_BOUND_TEXTURE` is set, `bound_textures` lists the
requested BMP files retained under `textures/` even without `--dump-frames`.
These images are separate from framebuffer and screenshot comparisons.

With `--trace-preset` or `--host-channel`, the optional `trace` object records
the requested channels and capture status. For a decoded file it also records
the file and report names, event counts, recorded losses and validation
messages. Capture failures retain the run outcome and include diagnostic
details. See [Inspect host traces](../how-to/inspect-host-traces.md).

## Xbox dashboard storage

Set `CXBX_SYSTEM_PARTITION` to an absolute directory path to mount partition 2.
Use either an installed system tree with `xboxdashdata.<version>` and `XODASH`,
or a recovery tree containing sibling `XDASH`, `XDASHDATA` and `XODASH`
directories. In a recovery tree, the dashboard's versioned directory maps
to `XDASHDATA`. Fonts and audio come from `XDASH`. An installed versioned
directory takes precedence. Without the setting, partition 2 uses the XBE
directory.

Use a matching dashboard XBE and data set. The dashboard checks resource
blocks as it reads them. A mismatched XIP can cause a return to firmware.
The emulator rejects write opens and deletes through the explicit system
mount. Partition 1 uses `CxbxPartition1` under the title storage root.
The dashboard creates its own drive links, so X and Y caches can start empty.

To check a dashboard copy with isolated storage in PowerShell, substitute
your local paths in this command.

```powershell
uv run python tools/run_title.py D:/dashboard/xboxdash.xbe --exe build-mcpx/src/cxbx/cxbx.exe --profile raw --isolated-data --env CXBX_SYSTEM_PARTITION=D:/recovery --env CXBX_KEYBOARD_PAD=1 --seconds 48 --shots 7
```

Leave title profiles enabled for dashboard ID `FFFE0000`. The dashboard
draws its text in pixel coordinates and resolves a 1280×960 scene to
640×480. Check the notice text, the highlighted OK button and the moving
grid together. Once the menu appears, use the arrow keys to move, Space
to select and C to go back. Add `--frame-profile` to measure presentation
intervals. Pushbuffer capture uses software rendering and changes the timing.

## Controller replay

For HLE XInput, `CXBX_INPUT_SWAP_SEQUENCE` uses the same controller state
format as `CXBX_INPUT_POLL_SEQUENCE`. Its positions count successful
swapchain presentations since the first connected port-zero read. Movie
overlays also advance this count. The first state starts at zero.

The runner records `log.input_swaps` as triples of sequence index, relative
presentation count and absolute controller poll. The absolute presentation
at the first read is `log.swap_origin`. Each entry in `log.swap_previous`
gives the relative presentation at the read immediately before that change.
The first entry is zero. The runner checks returned states
in `log.recorded_pad` against those polls when comparing runs. Presentation
counts are independent of the number of input reads and of wall time.
See [Compare gameplay frame times](../how-to/compare-title-runs.md#compare-gameplay-frame-times-across-titles)
for recording and replay commands.

## Frame performance

Use `--frame-profile` to record individual Vulkan render intervals and
128-swap CPU timing windows. The runner writes `frames.html` beside the log
and stores a `frame_profile` summary. Rebuild the report offline with
`python tools/frame_profile.py RUN_DIRECTORY`. The report covers up to
60,000 intervals. It flags missing records and reports unavailable GPU times
separately. The first presentation starts the clock. The report shows the
median, 95th and 99th percentiles and counts intervals of at most 16.667 ms
as a 60 Hz reference. This includes menus and loading. A title can target a
lower rate.

To isolate combat from menus and loading, run
`uv run python tools/frame_profile.py RUN_DIRECTORY --frames 3600 4099`.
The inclusive range uses `VULKAN| profile` frame numbers starting at one.
It prints JSON with interval percentiles, median draw count, mean costs
and GPU sample count. It leaves the full report intact and rejects
resets, malformed records or missing intervals in the requested range.
Check the scene visually in each run. Equal frame numbers can cover
different opponents, camera angles and draw counts.

For the [Dark Alliance tavern run](../../tools/dark_alliance.example.toml),
compare the standing player at 125–129 seconds and movement at 129–137
seconds. Look at `reads` in the Vulkan frame records. The game clears
a 512×128 shadow image for each actor and samples it over the 640×480
scene. Keeping both images on the GPU leaves one readback per frame
in these scenes. NV2A tracing and capture can change this path, so use
frame profiling alone for timing comparisons.

For a live guest, `summary.json` also includes a `process_profile` snapshot
taken just before cleanup. `user_ms` and `kernel_ms` count cumulative CPU
time across guest threads, including startup. `working_set_bytes` and
`peak_working_set_bytes` measure current and peak resident memory.
`private_bytes` measures private committed memory. Compare runs with the
same duration and inputs. A failed query records `error` in the snapshot.
Rebuilding the frame chart from the log cannot recreate process counters.

The chart preserves the longest interval in each group of frames. Hover
over a bar to locate the corresponding log line. The report compares the
fastest and slowest tenths. `transform` measures CPU vertex processing
per swap. `longest` gives the duration of the largest individual transform
call and `Shader` identifies its shader by hash. CPU draw and texture
times include waits inside those calls. GPU execution can overlap CPU work.
Wall time includes pacing. Adding these columns together gives a misleading
total. The `wait` column measures time spent checking and waiting for batch
completion, including fence reset. A paced swap can overlap GPU execution
with its deadline wait, so a short fence wait can accompany a longer GPU
time. Queue waits lasting at least one millisecond and half the interval
are counted as a diagnostic hint.

For 2D textures, the optional `VKTEXCOST|` record refers to the Vulkan
interval with the same frame number. Older logs leave these fields blank.

- `hits` counts binds that matched the resident image. `cold`, `changed`
  and `uncached` count uploads with no comparable snapshot, different
  contents and a source ineligible for caching, respectively.
- `reuploads` counts further uploads to the same entry in that interval.
  `superseded` counts pending updates replaced before a draw. Restoring
  the resident contents can count both a superseded update and a hit.
- `indexed` counts uploads decoded from indices by Vulkan. `palette_changes`
  counts those with identical indices and a different palette or offset
  table. Textures expanded earlier in the HLE arrive as ordinary pixels.
- `drains` counts batches submitted to reclaim space for a 2D upload.
  `decode` and `copy` measure CPU microseconds spent converting pixels
  and writing staging memory. A draw can trigger a deferred upload, so
  draw and texture times can overlap.

Overall uploads and bytes also include cube and volume textures. When
the renderer decodes linear palette indices directly into staging memory,
the same work appears in both decode and copy.

The optional `D3DTEX|` record counts byte texture binds, the subset using
a palette and the number of source texels across those binds. `expand`
measures CPU microseconds spent converting pixels in the HLE. A bind
passed to the renderer as indices can contribute texels with zero HLE
conversion time. Check `indexed` and `decode` for the renderer work.

For a raw framebuffer, `VKSCANOUT|` records the source width, height and
CPU microseconds spent scaling and copying into staging. The report calls
this time `scanout`. GPU time includes the raw upload on queues with
timestamp support. When a complete
profile has only raw intervals, the runner groups them into consecutive
128-frame windows and drops the incomplete tail. Comparisons require
three complete windows on each side and a common timing source. No HLE
draw time is inferred from a raw frame.

The CPU measurements cover the thread that calls `Swap`. Each
`D3DCOST|` record summarizes one swap interval. Vulkan intervals end at
presentation, so pacing and presentation can shift the boundaries.

The CPU vertex shader table ranks up to 20 program hashes by total transform
time across complete 128-swap windows. Each `VSHCOST|` record counts successful
CPU transforms for one hash. The runtime tracks 64 hashes per window and
reports draws beyond that capacity. Repeated indices within a draw count once
when the transformed vertex is reused. The tail column sums each draw's
remainder after grouping by four, regardless of the active vector width.
Execution includes worker scheduling and projection. Transform also includes
input decoding. Compare execution time per vertex for the same hash across
runs to account for different amounts of work.

The guest memory table groups `D3DREAD|` records from complete 128-swap
windows by operation. Compare total time and mean time per call to
distinguish frequent small reads from expensive protection checks.
`range` checks memory protection. `vertices` copies the source span used by a
draw, including gaps between indices. `texture` reads a binding header and
its descriptor together. `descriptor` counts separate descriptor reads,
including refreshes after registration. `palette` covers headers and colors.
Requested bytes include failed attempts and repeated ranges, so they can
exceed the size of guest memory.

| Column | Meaning |
| --- | --- |
| `guest`, `returns` | Elapsed milliseconds in the guest role and transfers back to the host. Timing requires FS content swapping and includes interruptions. |
| `cpu_draw` | Total time in the CPU vertex shader draw path. |
| `prepare` | Time left in that path after transforms, clipping and submission. Includes stream access and index handling. |
| `clip`, `submit` | CPU triangle clipping and sending transformed geometry to the backend. |
| `deferred`, `stage` | Applying deferred graphics state and staging textures. |
| `range`, `checks` | Time spent validating guest memory or copying checked ranges and the number of calls. This can overlap preparation and texture handling. |

Use the same controller input and compare intervals with similar draw
counts. Guest timing reads the host clock at each role transition, which
can affect busy titles. Repeat without profiling to check normal behavior.

For a separate diagnostic run, add `--env CXBX_D3D_DRAW_TRACE=1` to link
the fastest and slowest intervals to the draw inspector. Add
`--env CXBX_THREAD_SAMPLE_MS=2000` for guest instruction and return
addresses. Waiting threads can appear frequently. Both options affect timing.

Use `--present-max-gap-seconds 5` to monitor presentation. After a gap
exceeds the threshold and the 500 ms reporting allowance, the runner saves
the latest 64 KiB of the log in `stall.log` once. The sample must still be
in that log window. The full log supplies the eventual regression verdict.
Presentation can continue even when the game repeats a frozen image.

DirectSound HLE and MCPX output share a 48 kHz stereo SDL3 stream.
The `AUDIO| SDL3 wasapi` log entry reports the Windows device rate and period.
The software mixer uses stereo panning for positional voices. SDL follows
the default endpoint. After an open failure, a write failure or a callback
stall, the mixer keeps running silently and retries the device. Look for
`AUDIO| Playback resumed`. If SDL initialization itself failed, restore
the audio driver and restart the guest.

Set `--env CXBX_AUDIO_STATS=1` for one line per second of submitted audio.
`queued_frames` and `queued_ms` measure the SDL input queue just after
submission. Device and operating system latency are additional.
`period_frames` is the latest requested size in 48 kHz frames.
`underruns` counts SDL pulls requesting more data after the first submission
on this stream. It is separate from guest packet underruns.
`producer_cpu_ms` measures Windows thread CPU time for mixing and submission
over the last interval. Short intervals can round to zero.

The MCPX mixer supports buffer voices and streamed PCM16 and Xbox ADPCM
voices. For Baldur's Gate Dark Alliance, the
[tavern scenario](../../tools/dark_alliance.example.toml) checks for
at least 90 seconds of process audio across a 165-second run. Menu
effects alone can play even when the stream is silent. Check the
per-second levels during dialogue as well.

The first [Dark Alliance II scenario](../../tools/dark_alliance_ii.example.toml)
skips the opening movies while audio packets are queued, starts a game
as Dorn and follows The Trade Way. It checks for at least 35 seconds of
process audio and samples three gameplay frames. Inspect the terrain
below the health bar and the conversation with Keaira. A visible HUD
alone can hide a clipped scene. The second scenario leaves the opening
movies running for 60 seconds with no input. It checks the movie opens,
SDL reporting and at least 35 seconds of active process audio.

Set `--env CXBX_APU_MUTE=1` to disable MCPX output. The effective option
is recorded in `settings.options`. With MCPX enabled, the mixer consumes
stream banks even during silent fallback. Use an active endpoint for loopback checks.

With `--audio-source process --audio-min-present-seconds 10`, the runner
enables both capture and presentation monitoring. `audio.start_tick_ms`
records the host tick when the recorder signals readiness.
`log.audio_present_bins` lists the zero-based seconds from that tick
with a progress sample. `audio.present_seconds` counts the complete bins
that also meet the [audio activity threshold](../how-to/compare-title-runs.md#check-process-audio-during-presentation).
Missing capture or invalid progress makes the check inconclusive. Use
the compatibility runner for a pass or fail verdict. The title runner
prints audio issues and saves the evidence for that verdict.

With `--audio-max-quiet-present-seconds`, also supply
`--audio-min-present-seconds`. The start of activity is the zero-based
`audio.first_active_present_second` relative to capture readiness.
`audio.longest_quiet_present_seconds` counts consecutive quiet windows
with presentation samples after that point. Both metrics are unavailable
when no active window has a presentation sample.

The process overlap check also measures `audio.continuity` in 10 ms
blocks. It reports the first active block and the count, maximum length
and total duration of quiet intervals of at least 60 ms between active
blocks. This excludes initial loading and silence at the end of a
capture. `audio.onset_from_first_present_ms` estimates the time from the
first successful presentation to the first active block using recorder
readiness as the capture origin. This includes any intentional intro
silence and capture latency. It cannot measure lip-sync.

For complete audio traces, `trace.lifetimes.audio_refilled` counts empty
queues followed by a first packet on the same stream generation.
`audio_no_refill_observed` counts drains with no later refill in the
capture. `trace.audio_refill_us` gives the count, total and maximum
elapsed microseconds for paired events. Records are ordered by the capture
clock. More than 8,192 transitions disables pairing and sets
`audio_refills_untracked`. Check for loss and incomplete captures before
interpreting the counts. Other streams can keep playing throughout an
idle interval.

An observed presentation stall also triggers a short thread sample. Use
`--sample-timeout` for a guest expected to exit before its deadline. The
compatibility runner sets this for exit and reboot scenarios. The runner
checks the guest PID and launcher relationship before sampling and records
the outcome in `thread_sample`. Inspect `threads.txt` for instruction
addresses, including waits. A late exit during sampling still counts as a
missed deadline. For probes, `log.probe_started` and `log.last_passed_check`
distinguish a startup timeout from a hang during a check.

## Diagnose startup waits and black frames

Use short diagnostic runs because tracing can change timing and produce large logs.

| Symptom | Option for `run_title.py` | What to check |
| --- | --- | --- |
| Vulkan device loss or a driver-specific rendering problem | `--env CXBX_VK_DIAGNOSTICS=1` | Check the selected driver, active labels and [GPU checkpoints](../explanation/vulkan-nvidia.md). Compare the failing Vulkan call with the last recorded and executed commands. |
| A checkpoint points to a specific draw | `--env CXBX_VK_TRACE_DRAW=19:3` | Replace `19:3` with the one-based batch and draw. Inspect `VKDRAW\|` and `VKVTX\|` on the next run. |
| The main thread waits indefinitely | `--env CXBX_SYNC_TRACE=1` | Match `SYNC\| set-event` to the waiting handle. For alertable waits, `queue-apc` reports the target handle, three arguments and whether the host accepted the request. |
| A draw produces a single point | `--env CXBX_D3D_DRAW_TRACE=1` | Compare `VSH\| load` and `VSH\| state` slots. A state program must load before it can write constants. Check changed registers against `cpu_geometry` bounds. |
| A target disappears after a switch | `--env CXBX_SURFACE_CONTAINER_TRACE=1` | Follow the color and depth pointers in `SURFACE\|` records through binding, queries and release. A null depth pointer is valid. |
| Geometry covers the viewport but stays invisible | `--env CXBX_VK_DRAW_TRACE=1` | Compare `VKVTX\|` positions and texture coordinates with `VKTEX\|` alpha counts and `VKDRAW\|` blend factors. |

## Termination and capture

`launcher_exit` is null when the runner stopped the launcher.
`log.batch_exit` is the recorded batch exit or null when unavailable.
`log.fatal_lines` retains its historical combined marker count. Use
`log.fatal_messages`, `log.termination_lines` and `stop_reason` to distinguish
cleanup from failures. See [Compare title runs](../how-to/compare-title-runs.md).

The capture helper measures the real Win32 client rectangle. This avoids both
the old hard-coded title-bar offset and false image scores from desktop pixels.

## Visibility threshold

`--until-visible` stops after a frame has at least 1% non-black sampled pixels
and the requested color variation (`--visible-colors`, default 32). This is a
bring-up optimization, not a correctness verdict. Regression gates should use
frame CRCs or golden images.

To capture a run, see [Debug a title](../how-to/debug-title.md).

For replay contracts, see [NV2A capture reference](nv2a-capture.md).
