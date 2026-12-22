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

The chart preserves the longest interval in each group of frames. Hover
over a bar to locate the corresponding log line. The report compares the
fastest and slowest tenths. `transform` measures CPU vertex processing
per swap. `longest` gives the duration of the largest individual transform
call and `Shader` identifies its shader by hash. CPU draw and texture
times include waits inside those calls. GPU execution can overlap CPU work.
Wall time includes pacing. Adding these columns together gives a misleading
total. Queue waits lasting at least one millisecond and half the interval
are counted as a diagnostic hint.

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
