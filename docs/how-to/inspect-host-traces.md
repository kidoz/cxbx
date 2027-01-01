# Find the first change in a host trace

[How-to guides](README.md)

Use Python 3.15 from the repository root. Start with a completed capture or
make a short recording with a trusted XBE. Keep logs, reports and captures
local. They can contain title information, register values and addresses.

## Capture a run

With the configured emulator and a built PFIFO probe, run

```powershell
python tools/run_title.py tests/suite/probes/nv2a_pfifo/bin/default.xbe --isolated-data --shots 0 --seconds 8 --trace-preset gpu
```

Open `trace.html` in the printed run directory. It works offline. Click an
event count to filter the displayed window, search for a register value, or
click a timeline mark to see the thread slot and local sequence number.
Orange marks indicate highlights. Read the capture status before interpreting
a gap. Keep `events.evt` to inspect other windows later.

| Preset | Host channels | First things to look for |
| --- | --- | --- |
| `gpu` | `d3d,mmio,nv2a` | Register writes, submitted methods, D3D Clear result |
| `sound` | `audio,media,sync` | Packet starvation, display presents and waits |
| `waits` | `sync,d3d` | Timeout, longest dispatcher wait and D3D waits |

Use repeatable `--host-channel` options for a narrower selection. They combine
with the preset and existing `CXBX_TRACE` settings. Managed capture chooses a
fresh output file, so omit `--env CXBX_TRACE_EVT_FILE=...`. The existing
`--profile trace` enables exception logging independently. Tracing can change
timing and produce substantial output. Use short runs and the same settings
on both sides of a comparison.

For a [scenario plan](compare-title-runs.md), put `trace = "gpu"` (or another
preset) in the scenario. Each attempt gets its own capture and report.
A requested trace needs at least one event from the requested set. Missing,
empty, invalid or lossy traces make an otherwise passing attempt inconclusive.
A failed guest check still fails. The batch comparison checks run outcomes
and checkpoints. Use the thread comparison below for event arguments.

## Record only the first matching interval

Use the updated runtime for trigger, compact, wait and stream diagnostics.
The reader still accepts earlier captures. A trigger enables its own channel.
For example, to keep audio and scheduling context around a starvation event,
run

```powershell
python tools/run_title.py $xbe --trace-preset sound --trace-trigger audio_starved
```

| Trigger | First matching event |
| --- | --- |
| `audio_starved` | Stream starvation reported by DirectSound |
| `failed_hresult` | Recorded D3D return with the HRESULT failure bit set |
| `nv2a_method` | NV2A method dispatch, useful for checking the recording path |

The drainer keeps up to 1,024 complete logical events before the match and
256 after it. These limits apply in **drain order**. Different threads can
reach the drainer in different batches. The recording ends when full or on
orderly shutdown. The title keeps running. The limit covers the event file
only. A forced stop can interrupt the last batch. The report marks a missing
end marker invalid. If no trigger fires before orderly shutdown, the status
is `not_triggered` and the pre-trigger history is discarded. Triggered
captures cannot establish a full-stream comparison and yield an inconclusive
comparison. Use full captures to compare runs.

The raw setting `CXBX_TRACE_TRIGGER` needs `CXBX_TRACE_EVT_FILE` and the
corresponding channel enabled. Control records use reserved slot 0. The HTML
report identifies the trigger separately from the event counts. A scenario
may use `trace_trigger = "audio_starved"` and `compact_mmio = true`.
A requested trigger with no hit makes a passing scenario inconclusive.

## Audit HLE resolution

An XRef-only fatal reports the guest return address and, for a direct call,
its target and registered XRef save index. `HLE| xref-stub` records the same
address-to-index mapping during installation. Use `cxbxdbg xrefgaps` on the log
and title image to find unhooked wrappers without rerunning the title.

For a wider coverage review, run `tools/xdkaudit/xdk_audit.py` with
`--corpus-root <directory-of-xbes>`. Add `--run-root <directory-of-run-logs>`
to classify skipped registrations into unregistered libraries and intentional
native D3D, DSound, XACT, network, or `CXBX_HLE_SKIP` paths. `--json` emits the
same requirements and skip rows for offline planning.

## Diagnose polling and waits

Use `--compact-mmio` (or `CXBX_COMPACT_MMIO=1`) to summarize the four
32-bit comparison paths. The original verbose text is the default.
Each producer tracks the guest instruction address, MMIO address and both
operands. The drainer prints count **deltas** for a repeated comparison.
`tools/analyze_hang.py` adds the deltas. A full queue or unavailable slot
falls back to the original text. Binary access recording is independent.
Forced termination can lose pending deltas.

With `--host-channel sync`, look for `wait_begin`, `wait_object` and
`wait_end` for KeWaitForSingleObject and KeWaitForMultipleObjects.
The ID is the low 32 bits of the entry sequence number within a slot.
A zero timeout is an intentional poll. The end record distinguishes
satisfaction, timeout, paced display progress and the existing permissive
fallback for unsupported objects. The winner is a zero-based index when
applicable. `0xFFFFFFFF` means there is no individual winner.
An unmatched begin can reflect a blocked thread, a stopped capture or loss.
Reproduce the WaitAny and WaitAll cases with the `kernel_wait_multiple` probe.

### Find a changed NT signal or wait

On Windows HLE, capture the same trusted XBE and workload twice. Use a
known good run as `$reference` and the suspect run as `$candidate`. Set
both variables to the corresponding directories containing `summary.json`.

```powershell
python tools/run_title.py $xbe --isolated-data --shots 0 --seconds 8 --trace-preset waits
python tools/diagnose.py $candidate --baseline $reference
python tools/diagnose.py $candidate --baseline $reference --json
```

Check the guest assertions even when the process exits successfully. Read
`comparison.sync_comparison` for the first changed operation per producer,
guest return address, source file and suggested check. `changed_wait`
shows the next aligned wait with a different result, if found. If producer
roles are ambiguous, inspect the slots and supply `--thread 3 --baseline-thread 2`
with the actual candidate and reference slot numbers.

In the trace report, follow `nt_begin`, indexed `nt_operand` records and
`nt_end` by producer slot and entry sequence. The end gives the stage and
raw NTSTATUS. Compare the resource IDs within one run to follow duplicates
and handle reuse. Zero means unknown. Signal-and-wait puts the signal
first. For NT waits, `supplied` includes both polls and timed waits.

Look in `sync.open_waits` and `sync.recent_waits` for up to four candidate
signal attempts per operand on the first eight operands. Check each
attempt's status. An observed signal alone cannot identify the thread
that consumed it. `ke_change` observations use dispatcher addresses only.

Full coverage applies to instrumented operations during a complete sync
capture. The analyzer tracks up to 8,192 NT operations and 32,768 operands.
If it reports limited coverage, repeat with a shorter workload, a clean
exit and no trigger before concluding a call was missing. Older binary
captures can lack NT events. The optional `--env CXBX_SYNC_TRACE=1` text
audit records some attempts without their status. See the
[controlled wait experiment](../explanation/wait-tracing.md).

## Follow audio packets

Filter `audio_submit` and `audio_finish` by `stream` and `packet`. A stream
ID represents one lifetime. The pair identifies a packet even when sizes
repeat or callbacks occur on another thread. Submission records include
queue depth. Completion status includes success, flush (`0x80004004`) and
playback failure (`0x80004005`). `audio_underrun` includes stream and
buffer state. The original byte-count events remain available. Treat their
counts separately from the lifecycle events. The report retains at most
8,192 unmatched waits and 8,192 unmatched packet records. It counts
overflow as untracked. Unmatched records alone do not prove a leak.

Follow `audio_delivery` after completion to distinguish callback entry
and return, event delivery success or failure, and no completion target.
Check `sync.failed_delivery` and `sync.open_callbacks` in the JSON report.
A stopped capture can leave a callback open.

## Inspect a specific moment

`trace_report.py` accepts the run directory or an individual `.evt`, including
files left by the conformance runner. For example, with a built probe,

```powershell
python tools/xtest/xtest.py run --emulator cxbx --probe nv2a_pfifo --no-build --host-channel nv2a --host-channel mmio
$trace = 'tools/xtest/out/nv2a_pfifo.evt'
python tools/trace_report.py $trace --channel nv2a --tail --limit 12
python tools/trace_report.py $trace --event nv2a_method --json methods.json
```

Read the slot in the output, such as `t3`. Use that number for `--thread`.
The OS thread ID can change on each run. To find the first matching event
on that thread or return to an exact local sequence number, run

```powershell
python tools/trace_report.py $trace --thread 3 --around nv2a_method --limit 15
python tools/trace_report.py $trace --thread 3 --around 12 --across-threads --html context.html
```

For audio, try `--around audio_starved` on the reported thread. Add
`--across-threads` to see nearby presents and wait completions. This option
rescans the completed file and selects the nearest timestamps across all
channels. Times are microseconds from the first recorded event. Multiple
events can share a timestamp. Only producer-local order is guaranteed.

Counts, highlights and integrity checks cover the entire capture. The default
window holds 24 events in the terminal or 2,000 when writing HTML or JSON.
`--limit` accepts 1 through 50,000. Browser filters act on this window.
A highlight outside it supplies the arguments for another `--around` query.
JSON preserves raw ticks and local sequence numbers as decimal strings so
64-bit values survive JavaScript parsing. For the complete canonical text
stream, use `python tools/traceevt.py $trace`.

## Compare a known-good run with a candidate

Reproduce the same scene, inputs and capture settings. Inspect the event mix
of both traces to identify corresponding producer slots. Slot numbers describe
attachment order and may differ between runs.

```powershell
python tools/trace_report.py candidate.evt --thread 3 --compare baseline.evt --baseline-thread 4 --channel nv2a --limit 31 --html change.html --json change.json
```

Comparison checks event IDs and integer arguments in producer order. It
ignores timestamps, thread identifiers and the envelope sequence number.
It reports the first differing position, including an early end of stream.
The comparison stops retaining context after the window fills and keeps
validating both files through EOF. Toggle the baseline in HTML to inspect
the surrounding events. A match applies only to the selection.

Payload fields such as D3D `seq`, handles and wait times participate by
default. Use repeatable `--ignore-field` options only when you understand
what may vary. The report lists ignored fields. D3D durations pair the
current Clear producer's outstanding call and return by slot, API and
payload sequence. An unpaired call can reflect a truncated capture.

| CLI exit | Meaning |
| --- | --- |
| 0 | Usable selection or matching comparison |
| 1 | First difference in two usable selections |
| 2 | Bad arguments, unreadable input, missing selection, invalid evidence or recorded loss |

The report flags unknown events, malformed continuation groups, missing
thread attachments and backwards or repeated sequence numbers. Gaps alone
are normal because other channels can be disabled. A drop marker reports
lost events at drain time. It cannot identify their exact position. A forced
stop can also lose a tail without leaving a marker. A clean decode does
not certify a complete run.

## Recover a crash snapshot

When a run ends early, check for the emergency recorder in the log.

```powershell
python tools/trace_report.py run.log --flight --list-dumps
python tools/trace_report.py run.log --flight --dump last --tail --html flight.html
python tools/trace_report.py run.log --flight --session 1 --dump 2 --html second.html
```

The index shows byte offsets, the newest exception by tick and each
snapshot's footer and fallback counter. Session and dump numbers start at
one. Choose `--session` when the log contains multiple sessions. The default
is the last snapshot, including an incomplete tail. Review the warnings
before selecting an earlier snapshot. Overlapping snapshots can contain
the same events and cumulative fallback counters. Never sum them.

The reader decodes the chosen `FLIGHT|` snapshot separately from
the binary stream. The snapshot contains recent per-thread history and may
start partway through a group. Slot 65535 is a shared fallback without a
single producer order. Its overwrite counter is reported as loss. An
exception here can be handled by the guest. Check the log and launcher
outcome before attributing a crash. External termination may leave no dump.
Snapshot comparison is disabled because the rings can start at different
points. Guest `XT|` checks and goldens remain separate.

## Group failures across completed runs

Run `python tools/trace_crashes.py $runs` on a directory of completed
title runs. Add `--json` to print every member of each group. New runner
summaries include `crash` when matching evidence exists.

The grouper searches the last 2 MiB of each log for an exception matching
the nonzero batch exit. It prefers an explicit `UNHANDLED|` address. A
matching vectored exception alone is weaker evidence. A handled exception
in a successful run does not create a group.

A host module plus relative address survives relocation. Guest addresses
use the matching title's section and symbol sidecar when present. A
`near` label is the nearest preceding symbol in the same section and does
not prove function ownership. The grouping key includes the XBE hash,
exception code and location. Older summaries without the hash fall back to
title identity and are labeled unverified. Check runtime versions before
treating similar failures as one defect.

## View a window in Perfetto

```powershell
python tools/trace_report.py $trace --perfetto window.json --tail --limit 5000
```

Open the export in a local Perfetto viewer or Trace Processor. The
[Chrome JSON format](https://perfetto.dev/docs/getting-started/other-formats)
export uses one track per slot and one instant per selected event.
Paired D3D calls, waits and NT calls produce duration slices. A start can
fall outside the selected window. Cross-thread audio flows require a
unique submission and completion in the window with matching stream,
packet and byte count. The export includes raw tick and sequence strings and
capture quality. For a comparison, the export covers the candidate window.
