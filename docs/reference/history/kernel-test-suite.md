# Legacy kernel-test record

[Historical records](README.md)

This undated record describes a previous manual run of a prebuilt OpenXDK
kernel-test XBE. It does not establish the status of the current conformance
suite. For current procedures, use [Run kernel conformance probes](../../how-to/run-kernel-tests.md).

## Conversion behavior recorded

The batch runner converted the input to `%TEMP%\kernel_test_suite.exe` and
copied `Cxbx.dll` beside it.

## Original run

- The XBE parsed successfully.
- The generated EXE was written successfully.
- The generated EXE loaded `Cxbx.dll` and reached `EmuInit`.
- Runtime detected the test as an OpenXDK application.
- The next blocker was process exit code `0xE06D7363` after OpenXDK startup.

## Native i686 follow-up on 2026-12-27

The prebuilt suite completed with exit code zero. Its log reported seven
failing groups on revision `b0a0238a`. Inspect the per-group verdicts even
when the process succeeds.

- `RtlAnsiStringToUnicodeString` received a 65,534-byte ANSI string.
  Its UTF-16 result exceeds the counted string limit. Returning
  `STATUS_INVALID_PARAMETER_2` for the oversized source resolved this case.
  The portable RTL probe now covers the same error.
- `KeInsertQueueDpc` and `KeRemoveQueueDpc` observed that the deferred
  callback had already run. The native queue tries to dispatch immediately
  below dispatch level. The suite expected the entry to remain removable.
- The Ke and Nt suspend and resume groups reported unexpected thread
  counters. With `CXBX_SUSPEND_TRACE=1` and thread sampling disabled,
  the trace showed targets in host waits, with logical suspension counts
  increasing while host suspension counts stayed at zero. The native
  runtime avoids suspending a thread inside host code.

The latter six groups still failed on the repeat run. The trace establishes
where the threads stopped. It does not establish a safe scheduling change.

## Scheduling follow-up on 2026-12-27

All 84 groups passed on native i686 with default FS swapping, with
`CXBX_FS_SWAP=0` and with `CXBX_SUSPEND_TRACE=1`. Each run finished with
zero assertion errors. The allocation tests still print expected allocation
failures. Count the group verdicts and `ERROR(line` diagnostics separately.

- The guest sets the active DPC byte at FS offset `0x58`. The kernel now
  leaves the callback queued while that byte is set. The portable
  `deferred` probe checks duplicate insertion, argument preservation,
  lowering IRQL and removal.
- A suspended native worker can now park at a safe kernel boundary.
  Non-alertable single-object Nt waits withdraw from the object during
  suspension and retain the original deadline. The
  `kernel_object_concurrency` probe checks that a runnable peer can consume
  the event through two levels of suspension. The check failed on
  `64f966dd` and passed after the scheduling changes.

The native handoff approximates single-processor scheduling. After a final
resume, a parked peer of equal or lower base priority can wait until the
caller yields, waits or exits, bounded by one millisecond. The follow-up
[wait changes](../../explanation/wait-tracing.md#interpreting-a-suspended-wait)
extend suspension to alertable and multiple-object waits. The concurrency
probe exercises single, alertable, WaitAny and WaitAll cases, including
full 64-handle sets and signal-and-wait with a single signal.
