# Diagnose a title run and check a suspected regression

[How-to guides](README.md)

From the repository root, use the project's Python environment and a trusted
XBE. A saved directory or summary runs offline. An explicit XBE runs guest
code with the current Windows permissions. The runner isolates saves and caches
for each invocation. The guest can still write next to the XBE.

## Collect one run

```powershell
$probe = 'tests/suite/probes/kernel_wait_multiple/bin/default.xbe'
python tools/diagnose.py $probe --seconds 6 --shots 0 --locks --checkpoint 'XT| #result kernel_wait_multiple verdict=PASS'
```

[Build the probe](../../tests/suite/README.md) first. Use `--exe` to choose
the launcher or set its path in the local tools configuration. The command
prints the run directory and writes `diagnosis.json` beside `summary.json`,
`run.log`, `events.evt` and the interactive `trace.html`. The JSON includes
the argument list for repeating the run with `tools/run_title.py`. Keep paths,
environment settings, addresses, screenshots and game data private.

The default capture enables file and HLE logging, frame profiling, NV2A
checksums and performance windows, compact MMIO comparisons and binary D3D,
sync, media and audio channels. Use `--locks` to add verbose synchronization
records and two-second thread samples. Use `--gpu` for short captures of
NV2A methods, HLE draw submissions and CPU vertex shader inputs.
These options can generate large logs and change timing.
For performance comparisons, use identical switches and repeat the run.

Diagnosis normally starts with fresh saves. To reproduce a failure across a
save and reload, add `--data-root $slot` to both launches. Use a dedicated
writable directory. The guest can modify its contents. Keep a separate copy
of the initial saves if a comparison needs the same starting state.

## Capture a missing mesh or a guest message

For geometry that disappears during clipping, capture the first CPU vertex
shader draw with its input registers and constants. Replay the log locally
using the host test executable from the same build.

```powershell
python tools/run_title.py $xbe --seconds 30 --isolated-data --env CXBX_VSH_DRAW_CAPTURE=1
build-min/tests/host/host_vsh_recompiler_test.exe --replay "$run/run.log"
build-min/tests/host/host_vsh_recompiler_test.exe --benchmark "$run/run.log"
```

Set `$run` to the directory printed by the runner. Replay checks each distinct
shader hash once. For CPU-only shaders, inspect the reported position and
fallback reason. For translated shaders, replay compares the outputs of the
CPU interpreter and the translated program. A successful replay cannot
establish that a particular mesh was visible.

The benchmark runs 20,000 vertices per executable shader in each mode.
`VSHBENCH|` reports single-vertex time. `VSHGROUP|` and `VSHWIDE|` report
time per vertex in groups of four and eight, respectively. All three use
nanoseconds. The wide timing appears when the CPU and operating system
support AVX and the build includes that path. Before timing groups, the
test compares every output component and raster mask with individual runs
using the captured vertex and up to seven variations. A mismatch fails replay.
Compare several runs on the same host with the same log.

For a live comparison, run the same controller input twice with
[`--frame-profile`](../reference/title-run.md#frame-performance). Add
`--env CXBX_VSH_NO_AVX=1` to one run to limit groups to four vertices.
Use `--env CXBX_VSH_SCALAR=1` to disable grouping. Compare CPU transform
times for similar draw counts and inspect the screenshots. Use the shader
hashes in the frame report to find the same programs in the benchmark.
Replay timing excludes vertex decoding, projection and rendering.

For a rejected draw, open `gpu.first_refused_draw` and repeat the capture
with its `rerun_env` setting. For example, to collect the stage 0 texture
at frame 72, draw 0, run

```powershell
python tools/diagnose.py $xbe --gpu --seconds 15 --env CXBX_D3D_DUMP_BOUND_TEXTURE=72:0
```

The runner copies the requested BMP into `textures/` under the new run.
Use `72:*` for each distinct bound texture in that frame. An unbound stage
or a draw that was never reached can leave `gpu.bound_textures` empty.
`gpu.shader_capture_lines` records the first line for up to 256 shader hashes.
Inspect `gpu.replay_argv` and use a trusted local test executable to replay.

### Inspect an HLE frame

Open the run's `draws-72.html` after either command below. The first command
captures a new run with GPU logging. The second reads an existing run.

```powershell
python tools/diagnose.py $xbe --draw-frame 72 --seconds 15 --env CXBX_D3D_DUMP_BOUND_TEXTURE=72:0
python tools/draw_inspector.py $run 72
```

Filter the table by shader hash or API. Each row shows the log line, texture
and shader bindings, blend factors, depth and alpha tests, color mask, culling
and stencil operations. A thumbnail links to the retained stage 0 texture
when available. The table shows up to 4,096 submissions and marks truncation.
These are HLE calls. A call may generate multiple primitives or be skipped.

`gpu.draw_review` gives the first location and count for each review hint.
For example, repeated constant-alpha blending without stencil can darken
overlapping triangles. Color writes can be intentionally disabled for a
depth pass. Confirm the effect with pixels from a reproducible scene.
`gpu.shader_submissions` ranks up to 16 vertex shaders by draw count among
the first 256 distinct nonzero hashes.

If the guest maintains a diagnostic string, sample a known readable buffer
at a hex address verified for that build. Use a multiple of four bytes up to
256. For example, with `$address` set to the buffer address in hex, run

```powershell
python tools/diagnose.py $xbe --seconds 30 --watch-text $address
python tools/analyze_hang.py $run --watch-text $address
```

`--watch-text` requests a 128-byte sample plus file and synchronization
tracing. In `audit.watch_messages`, the first observation in each group
retains up to three recent transfers, four synchronization events and four
pending locks. A contiguous legacy callback and stack record is preserved
with its explicit message. Nearby activity can belong to another thread.
The decoder accepts NUL-terminated
printable ASCII in the selected memory dump. Older explicit `WATCHDATA`
messages appear without an address filter. Sampling can miss transient
messages, and a message may persist across many reads. Check its first
appearance against the frame and the guest caller before assigning a cause.
Keep memory and shader captures private.

## Inspect the evidence

```powershell
python tools/diagnose.py $run
python tools/diagnose.py $run --json
python tools/diagnose.py $run --image path/to/default.xbe --json
python tools/analyze_hang.py $run --limit 20
```

- Start at the first missed checkpoint, guest verdict or termination. An
  exception that matches the exit code is weaker evidence than an explicit
  unhandled exception. Fault context and sampled stack words are leads.
  A timeout alone cannot establish a hang.
- On a matching fault, `stack.frames` follows up to 24 saved EBP links.
  Check `preceding_matching_faults` for earlier occurrences of the same
  exception code on that thread. A fault handler can itself fail.
  `stack.stop` records why the walk ended. Optimized code may omit these
  links. Supplying the XBE also checks direct calls in executable sections.
  `stack.scan_candidates` lists possible return addresses separately.
  The tool checks the recorded SHA-256 digest. For older logs, a match
  against eight fault bytes is explicitly weaker evidence. Only pass an
  image you have independently associated with the capture.
- In `audit`, inspect `read_starts`, `recent_transfers`, `first_file_issues`
  and the source line numbers. Open, duplicate and close records associate
  handles with guest paths. Check the requested offset, length and transferred
  count. Optional file probes, short reads at EOF and failed writes during
  teardown can be expected. Directory enumeration ending normally is excluded.
  The legacy level 2 file audit can wait up to two seconds for completion.
  Diagnosis uses level 1 and leaves pending transfers unresolved unless the
  log contains completion evidence.
- `audit.locks.cycle_candidates` follows guest owners on critical-section
  entries without a matching acquisition. Check the same owners in a second
  capture. Recursive acquisition, unnamed owners and dispatcher events supply
  no cross-thread dependency. `trace.open_waits` includes the observed wait
  objects. Loss and stopping a live process can leave unmatched events.
- Check executed kernel ordinals separately from HLE registrations, hooks,
  signature misses and XRefs. A miss cannot establish that the title invoked
  the API. Use [the coverage tools](compare-title-runs.md) for a static check.
- Compare screenshot variation, checksum counts, draw records and vertex shader
  fallbacks. An empty channel can mean the probe never used that path.
  A changing checksum alone cannot verify correct rendering.
- `gpu.hle_submissions` counts logged HLE calls separately from NV2A draws.
  `gpu.vertex_profile` reports CPU transform time per frame and estimated
  wall time per vertex over complete 128-frame windows. Worker threads
  can transform vertices concurrently.
- `host_frame_ms` reports medians and p95 of 128-frame host windows.
  `profile.frame_ms` ranks mean times per frame. `profile.elapsed_us` ranks
  total durations of paired trace events, including waits and audio packet
  lifetimes. Overlapping work means these values cannot be added to get CPU
  time. Use a matching workload for performance comparisons.
  `nv2a_profile` adds recorded software-renderer times. `trace.durations_us`
  covers paired waits, D3D calls and audio packet lifetimes. The file audit
  times host read and write calls, including inline waits. Pending calls only
  measure submission. Timings can overlap across threads and nested calls.
  They do not measure hardware GPU utilization.

## Compare a known run

```powershell
python tools/diagnose.py $candidate --baseline $reference --json
python tools/diagnose.py $candidate --baseline $reference --thread 3 --baseline-thread 2
python tools/diagnose.py $candidate --baseline $reference --max-slowdown 10 --bisect
```

Check `comparison.first_frame` for the earliest observed difference in
checksums, draw counts or visual samples. With HLE draw logging enabled on
both runs, `comparison.first_draw_difference` compares paired submissions by
frame, draw index, API, primitive, count and shared state fields. The
`changed` list names the differing fields. Resource handles are compared by
presence, and unmatched tails at the cutoff are ignored. Check the first
changed state against the first changed image before attributing a defect.

When both runs have complete NV2A captures for the same frame, inspect
`comparison.graphics.first_divergence` for the first changed record. If
the captures differ, `graphics.pgraph.first_divergence` can narrow it to a
replayed checkpoint and its `state_diff`. If the first changed frame is
known, both captures must target that frame.

For waits, inspect [the NT operation comparison](inspect-host-traces.md#find-a-changed-nt-signal-or-wait).
It runs automatically when both directories contain binary traces. For
crashes, look for the flight history finding. It requires a unique matching
instruction address and exception code on one producer in the last dump.

Use the producer slots from [the trace reports](inspect-host-traces.md).
The run verdict covers the summary. Separate comparisons report the first
changed file operation and, when selected, the first changed event on one
thread. File comparison uses log order, guest paths, offsets and results.
Thread comparison ignores elapsed milliseconds, wait IDs, object pointers,
call sequence numbers and handles. Use the trace report for exact comparisons.
Different schedules can change event order. Check identity, loss and partial
coverage before treating any difference as a regression.

By default the exit status indicates whether analysis succeeded. For a
`git bisect run` wrapper, build the revision first and pass `--bisect` with
a known-good reference, matching workload and an explicit checkpoint. The
tool returns 0 for a matching run, 1 for a new guest failure, lost checkpoint
or exceeded timing budget, and 125 for uncertain comparisons or unavailable
inputs. Timing checks require the same host and at least three windows per
run. The tool leaves checkouts and builds under the wrapper's control.
