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
NV2A methods and draws. These options can generate large logs and change timing.
For performance comparisons, use identical switches and repeat the run.

## Capture a missing mesh or a guest message

For geometry that disappears during clipping, capture the first CPU vertex
shader draw with its input registers and constants. Replay the log locally
using the host test executable from the same build.

```powershell
python tools/run_title.py $xbe --seconds 30 --isolated-data --env CXBX_VSH_DRAW_CAPTURE=1
build-min/tests/host/host_vsh_recompiler_test.exe --replay "$run/run.log"
```

Set `$run` to the directory printed by the runner. Replay checks each distinct
shader hash once. For CPU-only shaders, inspect the reported position and
fallback reason. For translated shaders, replay compares the outputs of the
CPU interpreter and the translated program. A successful replay cannot
establish that a particular mesh was visible.

If the guest maintains a diagnostic string, sample a known readable buffer
at a hex address verified for that build. Use a multiple of four bytes up to
256. For example, with `$address` set to the buffer address in hex, run

```powershell
python tools/run_title.py $xbe --seconds 30 --isolated-data --env CXBX_FILEIO_TRACE=1 --env CXBX_FENCE_DUMP=1 --env "CXBX_WATCH_MEM=$address,128"
python tools/analyze_hang.py $run --watch-text $address
```

`watch_messages` groups repeated observations and links the first observation
to the preceding file log line when available. It accepts NUL-terminated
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
- `host_frame_ms` reports medians and p95 of 128-frame host windows.
  `nv2a_profile` adds recorded software-renderer times. `trace.durations_us`
  covers paired waits, D3D calls and audio packet lifetimes. The file audit
  times host read and write calls, including inline waits. Pending calls only
  measure submission. Timings can overlap across threads and nested phases.
  They do not measure hardware GPU utilization.

## Compare a known run

```powershell
python tools/diagnose.py $candidate --baseline $reference --json
python tools/diagnose.py $candidate --baseline $reference --thread 3 --baseline-thread 2
python tools/diagnose.py $candidate --baseline $reference --max-slowdown 10 --bisect
```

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
