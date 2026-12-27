# Tracing a wait back to its signal

[Explanation](README.md)

When a game stops loading, a thread waiting for an event may be behaving
correctly. The useful question is which operation first differed from a
working run. Did the producer try to signal the expected event? Did the
handle resolve? What did the wait return to the guest?

The Windows HLE recorder links handle waits to resource lifetimes.
The [capture guide](../how-to/inspect-host-traces.md) shows how to compare
two runs and locate the first changed synchronization operation.

## One failed check, two different causes

On 2026-12-27, the unmodified
[`kernel_wait_multiple` probe](../../tests/suite/probes/kernel_wait_multiple/main.c)
passed all 36 checks on Windows HLE. A separate experimental copy changed
only the decision at the first `NtSetEvent(events[1], NULL)`, between
`nt.signal_after_timeout` and `nt.all.timeout`. It read one byte from
`D:\mode.bin` and closed the file before choosing the operation below.
All assertions stayed in place. These were deliberately induced guest
failures. The emulator handled both as expected.

| Input byte | Operation | Next WaitAll poll | Next WaitAny poll (`nt.any.second`) | Checks passed, both runs |
|---|---|---|---|---|
| 0 | Set event 1 | Timeout | Index 1 | 36/36 |
| 1 | Skip the set | Timeout | Timeout (`0x102`) | 35/36 |
| 2 | Set event 0 | Timeout | Index 0 | 35/36 |

WaitAll needs both events. Its timeout was identical in all three cases.
The next WaitAny exposed the difference. The signal already differed
**before the last passing check**. A debugger that stops searching at
that check would miss both causes.

Before the recorder change, six runs used the same experimental XBE, launcher and runtime DLL
(SHA-256 prefixes `6bc3dfc270b0`, `150ade58c787` and `4dc5af046d0d`).
The checkout was `c9d75bdb` with local changes. Each run used the default
profile, isolated saves, an eight-second limit, no screenshots,
`--trace-preset waits` and `--env CXBX_SYNC_TRACE=1`. Each guest exited
with code zero. The guest `CHK` and `#result` lines identified the failures.

The original captures had three limitations.

* **Binary coverage.** Every capture contained 28 logical events with zero
  reported drops. Seven `KeWaitForMultipleObjects` polls each produced a
  begin, two objects and an end. The probe's later `Nt*` waits and signals
  produced none of these records.
* **Comparison.** Comparing producer slot 2 against the first control with
  [`trace_report.py`](../../tools/trace_report.py) found the first difference
  at event 2 in all five comparisons, including the second control.
  The stack address of the first `Ke` object changed. With
  `--ignore-field object`, all five selections matched. Ignoring addresses
  can also hide a real object substitution.
* **Text evidence.** Matching `SYNC| create-event` to `SYNC| set-event`
  between the two adjacent checks distinguished all three inputs. The
  [`NtSetEvent` wrapper](../../src/cxbx/src/hle/kernel/kernel_emulation.cpp)
  prints the handle and caller even if pinning fails. The text alone cannot
  confirm success. [Diagnosis](../how-to/diagnose-title.md) flagged both
  failure modes. Without shared progress checkpoints its run comparison
  was inconclusive.

## What changed in the report

Repeating the experiment twice per input with the new recorder and
`--trace-preset waits` produced 212 events per control, 209 per skipped
set and 212 per redirected set. All six captures had zero reported drops.
The controls matched despite stack address changes. Both failure modes
pointed to the same guest return address, `0x00011792` in this test XBE.

| Input | First difference in NT operations | Next changed wait |
|---|---|---|
| 1 | Missing `set_event` | WaitAny changed from 1 to `0x102` |
| 2 | Different target object in `set_event` | WaitAny changed from 1 to 0 |

An unchanged event count hid the second error. Following the object
identity through the wait made the substitution visible. To investigate
a real failure, use the earliest difference to choose the next check.

| Evidence | First place to check | What separates the alternatives |
|---|---|---|
| Expected set absent from a covered interval | Producer at the control's guest caller | Did execution reach the call? Check the preceding branch or callback. |
| Set targeted another object | [Object handles](../../src/cxbx/src/hle/kernel/object_handles.cpp) | Compare the guest argument with its pinned resource across duplicate, transfer and close. |
| Set attempted on the right handle but failed | `NtSetEvent` and `EmuPinSyncHandle` | Separate rejection during lookup from a failed native call using the recorded stage and status. |
| Successful set followed by an unexpected wait result | [`WithWaitHandles` and `EmuNtWaitForMultipleObjectsEx`](../../src/cxbx/src/hle/kernel/object_wait.cpp) | Check operand order, reset, competing consumers, timeout and returned status. |
| Unexpected `Ke*` object consumption | [`GuestDispatcher::TryComplete` and `Consume`](../../src/cxbx/src/hle/kernel/guest_dispatcher.h) | Check signal counts and whether an unsuccessful WaitAll preserved consumable objects. |

A signal on the same object is a candidate explanation. Initial state,
other waiters and intervening resets can all change the outcome. A zero
timeout is a poll. An open wait at a forced stop is insufficient evidence
of deadlock.

## Interpreting a suspended wait

[Ke dispatcher waits](../../src/cxbx/src/hle/kernel/dispatcher_wait.cpp)
skip suspended workers when choosing who consumes a signal. For NT waits
the [suspension adapter](../../src/cxbx/src/hle/kernel/thread_suspend.cpp)
adds a private event to the host wait set. WaitAny uses the event to
interrupt the wait. On resume the worker retries with the original
deadline. WaitAll requires the event to be signaled along with the entire
guest set, so a partially resumed worker cannot consume any operands.
Guest indices, abandoned results and APC statuses retain their NT values.
A guest APC can start its own wait after the interrupted wait releases
its registration.

The trace shows only the guest operands. At the 64-object host limit
there is no spare slot. The scheduler waits on the entire set in intervals
of up to 8 ms and acknowledges suspension once the host wait has returned.
Signal-and-wait uses one atomic host operation for the first interval.
If that expires, only the wait continues with the remaining deadline and
the usual private event. Scheduling delays can extend suspension latency.
Raised IRQL, critical regions and logical-only suspension
profiles also bypass the private event.

## How correlation works

Each [NT call](../../src/cxbx/src/hle/kernel/sync_trace.h) has an entry,
ordered operands and an exit with a stage and raw status. The producer
slot and low 32 bits of the entry sequence join the records even during
nested calls. Signal-and-wait assigns distinct roles to its operands.
The recorder distinguishes an infinite NT wait from a supplied timeout.
Reading the value through an unvalidated guest pointer could change the
behavior of a failing call.

A shared resource receives an ID under the existing publication lock.
An alias keeps the same ID. A pinned wait can still reference that ID
after close and handle reuse. Zero indicates an untracked resource.
For dispatcher objects, `ke_change` observations are address hints.
Reinitialization clears the address history within the observed stream.

[Offline comparison](../../tools/trace_sync.py) pairs producers by a unique
first operation and guest caller or by explicitly selected slots. It
compares creation operation, caller and occurrence to align object
lifetimes across runs. Repeated creation at the same site assumes stable
guest order. Multiple creators at a site make the mapping ambiguous.
A changed operation can be followed by up to 32 aligned operations to
find a changed wait result on that producer. Other producers have their
own order. Candidate signals from another thread need independent
confirmation.

The writer preserves [24-byte records](../../include/cxbx/include/core/trace_record.h)
and atomic continuation groups. A two-object NT wait uses four logical
events with four records apiece, or 384 bytes before metadata.
At startup, binary sync tracing reserves about 6.5 MiB of extra queue
space for the first eight producer slots when memory is available.
The producer uses fixed words and the existing queue. The concurrency
probe dropped 19,666 of 20,810 events with the original queues. Three
repeat runs with the larger queues captured all 20,810 events each.
Other workloads can still overflow.

## Why use the existing recorder?

[QEMU's tracing guidance](https://www.qemu.org/docs/master/devel/tracing.html)
emphasizes state changes and fields that join related events. CXBX already
uses this pattern for audio stream and packet IDs. The experiment shows
the value of applying it to handles. A new viewer cannot recover an
operation that the producer never recorded.

[Perfetto distinguishes correlation from causal flows](https://perfetto.dev/docs/instrumentation/tracks-flows-and-correlation).
Group operations by resource. Draw a causal arrow only for an explicit
handoff, such as a dispatcher recording which queued request it completed.
Timestamp proximity and file drain order cannot establish this link.
[Windows Performance Analyzer](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/cpu-analysis)
can help when the question is which host thread readied another or how
long it waited to run. Guest handle identity still belongs in CXBX.

## Limits of the evidence

The experiment covers Windows HLE. The [translated runner](../../src/cxbx/src/portable/guest_threads.cpp)
has its own wait paths. Its guest tasks cannot be compared with this NT
history. Older recordings, trigger windows, missing final drains and
dropped events can still supply leads. They cannot establish that an
operation was absent. The [diagnosis report](../how-to/diagnose-title.md)
keeps guest outcomes, trace integrity and operation comparisons separate.

Other failure types need different evidence. Audio delivery records
distinguish a finished packet from an event signal or callback return.
A [frame comparison](../how-to/compare-nv2a-captures.md) can locate a
changed NV2A method and replayed state. A matched exception can narrow
flight history to one producer. None of those links alone proves the
cause of an unrelated wait.
