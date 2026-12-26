# Cross-platform porting plan

[Explanation](README.md)

The first target is a Linux host build that runs the same C++20 logic as
the Windows emulator. The next target is one headless Xbox probe on Linux.
Running a title also requires an execution backend, graphics, audio and input.
Windows x86 provides the reference for guest-visible behavior throughout the port.

## What builds today

The [Linux build](../../README.md#portable-host-tests-on-linux) compiles the
guest thread registry, PCM converter, Xbox ADPCM decoder and YUY2 converter
as static libraries. Windows and Linux link their tests to the same production
targets. Both builds also exercise the header implementations for thread
suspension, dispatcher waits, synchronization handles, stream ownership,
device requests, exception reporting, mapped ranges and the system memory arena.

| Boundary | Shared behavior | Host responsibility |
| --- | --- | --- |
| [Guest threads](../../src/cxbx/src/hle/kernel/guest_thread_registry.h) | Track priority, suspend counts and live guest membership by ID. Reset state on ID reuse. | Resolve aliases, create and join native threads, install guest TLS and stop a running thread at a guest boundary. |
| [Dispatcher](../../src/cxbx/src/hle/kernel/guest_dispatcher.h) | Coordinate recursive locks, event and timer reset rules, semaphore counts, deadlines, cancellation and atomic wait sets. | Supply guest dispatcher headers, service I/O completion callbacks and pace native display waits. |
| [Synchronization handles](../../src/cxbx/src/hle/kernel/guest_handle_table.h) | Allocate 32-bit guest IDs, share ownership across aliases, retain private references and transfer or close handles. | Back NT objects with host resources and perform alertable waits. |
| [Mapped ranges](../../src/cxbx/src/hle/kernel/mapped_range.h) | Walk the complete byte range, check access across region boundaries and reject gaps, wraparound or stalled queries. | Translate each host mapping into a readable region and its write permission. Windows uses VirtualQuery. Linux tests supply scripted regions. |
| [System memory arena](../../include/cxbx/include/core/system_memory_arena.h) | Decide whether an existing reservation can be adopted. | Reserve and commit pages. The Windows test also exercises a live reservation. |
| Media | Convert PCM channels and YUY2 pixels, decode Xbox ADPCM and manage stream lifetimes. | Deliver samples, present frames and acquire devices. |

The runtime owns one thread registry. Callers hold its mutex across a state
change and the corresponding host operation. A self-suspending thread releases
the mutex while waiting and reacquires it before returning. Its entry must
survive that wait. Closing a duplicate handle does not retire the thread.
Only a live guest contributes to the count returned by PsQueryStatistics.

## Synchronization and handles

Xbox Ke waits operate directly on guest dispatcher headers. One mutex protects
the readiness check and consumption of a complete wait set. WaitAny picks the
first ready object. WaitAll consumes nothing until every object is ready.
Notification events and timers stay signalled. Synchronization events, timers
and semaphore counts consume one signal per successful wait. A pulse satisfies
eligible queued requests before clearing the event. The dispatcher returns the
previous count on release, which a C++ counting semaphore alone cannot supply.

The portable dispatcher blocks on a condition variable. Windows periodically
services I/O APCs outside the dispatcher lock and rechecks direct guest writes.
Relative and absolute Xbox deadlines convert once to a steady clock deadline.
The display adapter keeps its existing 16 ms pacing for native D3D waits.
The raster worker pool uses C++ binary semaphores for chunk handoff.

Xbox NT events, semaphores and mutants, including XAPI mutexes, use aligned
guest IDs in the range `0x40000000` through `0x7ffffffc`. Duplicates share a
backing resource. Closing the last guest alias removes the guest ID immediately.
A retained reference or a pending wait keeps the resource alive. Private
references do not appear in PsQueryStatistics. The Windows adapter resolves
all operands before single, multiple or atomic signal-and-wait calls. It
releases the table lock before invoking the native wait. File completion and
audio notifications resolve the same IDs.

File, thread and NT timer handles still use the legacy publication table.
Windows supplies their native duplicates, alertable waits, abandonment and
completion delivery. A Linux execution backend will need equivalent adapters
for these operations. The shared tests cover the portable dispatcher and
handle lifetimes. Windows guest probes exercise their integration.

## Guest address space

The range walker uses host-sized addresses after translation. Keep Xbox
addresses and handles 32 bits at the guest boundary. A successful query
describes the mapping at that instant. The allocation owner must keep the
memory alive for the operation that follows.

## Migration order

| Work | Implementation and ownership | Completion check |
| --- | --- | --- |
| Shared libraries and tests (implemented) | Meson selects portable production targets before loading Windows dependencies. The Linux build stops after the portable tests. | Build on Linux and Windows, exercise ID reuse and split mappings, then run Windows guest conformance. |
| Synchronization and handles (shared core implemented) | Use the shared Ke dispatcher and guest synchronization IDs. Retain the Windows adapter for native objects and I/O delivery. | Run contention, timeout, cancellation and last-handle tests on both hosts. Compare the kernel threading, object concurrency and process statistics probes on Windows. |
| Guest address space | Give the runtime a per-session mapping owner. Add Linux reservation, commit, protection and release operations. Feed the range walker from owned mappings. Track reservation provenance explicitly because inaccessible pages alone do not identify an arena. | Verify collisions, partial commits, read-only boundaries, decommit, failed setup and teardown with live mappings on each host. |
| Headless guest execution | Separate XBE loading, kernel dispatch and session teardown from PE launch and window creation. Evaluate native 32-bit execution against a translated CPU backend using address placement, TLS, exceptions and callback re-entry as decision criteria. | A Linux process loads a small self-checking XBE, reaches a kernel export, writes a matching trace, exits and repeats with clean state. |
| Host services and titles | Add file, clock, controller, audio and Vulkan presentation adapters behind the existing subsystem interfaces. Start with headless output and deterministic input. Keep launcher UI work independent. | Compare probe goldens, frame captures, audio levels and repeated start/stop behavior. Then measure sustained title runs and resource counts on each host. |

## Acceptance and rollback

Port one operation at a time. Keep Xbox status codes, structure layout,
calling conventions and guest TLS transitions at the existing boundary.
Exercise the shared implementation on both hosts and the native operation
on its supported host. Use ThreadSanitizer for Linux concurrency tests and
the native Windows AddressSanitizer build for eligible host components.
Verify guest behavior through the [kernel tests](../how-to/run-kernel-tests.md).

Keep the previous adapter available until its replacement passes the same
checks. If a probe diverges, isolate the first differing result and revert
the affected adapter switch before moving another operation.
