# Cross-platform porting plan

[Explanation](README.md)

The current priority is to replace Windows-specific host services with
standard C++20 and cross-platform libraries. Keep OS calls at the boundary
where the host owns a device, process or native handle. Windows x86 provides
the reference for guest-visible behavior. Headless Linux execution follows
the host service migrations.

## What builds today

The [Linux build](../../README.md#portable-host-tests-on-linux) compiles the
guest thread registry, virtual memory manager, PCM converter, Xbox ADPCM
decoder, software mixer, playback buffers, APU output, voice model and YUY2
converter.
Windows and Linux link their tests to the same production targets. Both builds
also exercise thread suspension, dispatcher waits, synchronization handles,
audio polling, stream ownership, device requests, exception reporting, mapped
ranges and reservation diagnostics.

| Boundary | Shared behavior | Host responsibility |
| --- | --- | --- |
| [Guest threads](../../src/cxbx/src/hle/kernel/guest_thread_registry.h) | Track priority, suspend counts and live guest membership by ID. Reset state on ID reuse. | Resolve aliases, create and join native threads, install guest TLS and stop a running thread at a guest boundary. |
| [Dispatcher](../../src/cxbx/src/hle/kernel/guest_dispatcher.h) | Coordinate recursive locks, event and timer reset rules, semaphore counts, deadlines, cancellation and atomic wait sets. | Supply guest dispatcher headers, service I/O completion callbacks and pace native display waits. |
| [Synchronization handles](../../src/cxbx/src/hle/kernel/guest_handle_table.h) | Allocate 32-bit guest IDs, share ownership across aliases, retain private references and transfer or close handles. | Back NT objects with host resources and perform alertable waits. |
| [Mapped ranges](../../src/cxbx/src/hle/kernel/mapped_range.h) | Check access across region boundaries and reject gaps, wraparound or stalled queries. | Supply region information from the owned page table or from VirtualQuery for other Windows mappings. |
| [Virtual memory](../../src/cxbx/src/hle/kernel/page_reservation.h) | Track page state, validate spans and translate offsets to host pointers. | Reserve, commit, protect, decommit and release 4 KiB pages on [Windows](../../src/cxbx/src/platform/win32/host_pages.cpp) and [Linux](../../src/cxbx/src/platform/linux/host_pages.cpp). |
| [System memory and stacks](../../src/cxbx/src/hle/kernel/system_memory.h) | Allocate guest addresses, track usage and put an inaccessible page below each kernel stack. | The Windows launcher supplies a reservation in the suspended child. The runtime can also create a fresh reservation. |
| [Software audio](../../src/cxbx/src/core/null_audio.cpp) | Decode and mix PCM and Xbox ADPCM, manage playback cursors, retain events and schedule polling. | DirectSound translates native notifications. RtAudio delivers samples in the Windows runtime. |
| Video | Convert YUY2 pixels. | Present frames and acquire devices. |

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

Each guest process owns a 512 MiB system memory arena at Xbox addresses
`0xD0000000` through `0xEFFFFFFF`. Windows x86 needs the same host addresses.
The launcher reserves the range before the child starts and records success
in the child's launch snapshot. The child checks the entire reservation
before accepting it. Without a handoff, the runtime requests a fresh mapping.
An occupied range fails that request even if all its pages are inaccessible.

The portable allocator can place the arena anywhere and translate 32-bit
guest addresses into host pointers. The range walker checks every page
touched by a read or write. The caller must keep the allocation alive and
accessible while using the result. Freeing system memory decommits its
pages and retires the allocation record. A zero size frees the whole block.
An explicit size must round to the same page count. Allocation records can
be reused while guest addresses continue to increase.

Both backends require 4 KiB host pages. Linux uses anonymous mappings and
rejects unsupported cache and write-copy requests. The live
`host-virtual-memory` test inspects host permissions through VirtualQuery or
`/proc/self/maps` and exercises address collisions, guard pages, recommit,
concurrent allocation and teardown. The Windows `memory` guest probe also
checks the launcher handoff, memory statistics and kernel exports.

Arbitrary NT virtual allocations, XBE image reloads, contiguous physical RAM
and MMIO mappings still use Windows code. A headless Linux guest will need
those mappings and a CPU execution backend.

## Software audio

The silent playback clock uses std::chrono::steady_clock in 100 ns units.
Mixed voices use the output device's PCM timeline. Only committed buffer
writes reach the mixer. The APU copies the current command list under a
mutex and releases it before reading guest audio.

The [audio poller](../../include/cxbx/include/core/audio_poller.h) shares one
C++ worker among buffers at 10 ms and another among active streams at 5 ms.
Removing an entry waits for an active pass to finish. A paused or drained
stream leaves the list until playback restarts. A busy stream can skip a pass
so other streams keep progressing. Guest callbacks stay on guest threads.
The Windows DirectSound adapter owns each duplicated event handle while a
notification is armed.

Linux tests cover software mixing, cursor timing, notifications, concurrent
registration and teardown without a sound device. The APU test supplies an
in-memory sink and a guest page while the production mixer handles playback
and concurrent command updates. Windows guest probes also
exercise the DirectSound adapter, stream completion and captured output.

## Migration order

| Work | Implementation and ownership | Completion check |
| --- | --- | --- |
| Shared libraries and tests (implemented) | Meson selects portable production targets before loading Windows dependencies. The Linux build stops after the portable tests. | Build on Linux and Windows, exercise ID reuse and split mappings, then run Windows guest conformance. |
| Synchronization and handles (shared core implemented) | Use the shared Ke dispatcher and guest synchronization IDs. Retain the Windows adapter for native objects and I/O delivery. | Run contention, timeout, cancellation and last-handle tests on both hosts. Compare the kernel threading, object concurrency and process statistics probes on Windows. |
| Guest address space (system memory and kernel stacks implemented) | Use per-session reservations with explicit ownership. Extend the mapping model to NT allocations, the XBE image and hardware ranges as headless execution needs them. | Run live mapping tests on both hosts and the memory probe on Windows. |
| Host services (in progress) | Prefer the standard library for clocks, workers, locks and file operations. Use existing cross-platform libraries for device I/O. Software audio buffers and polling are shared. Next isolate host file and directory operations from Windows handles. | Run production host tests on both systems. Compare Windows guest results, including captured audio and repeated start and stop. |
| Headless guest execution | Separate XBE loading, kernel dispatch and session teardown from PE launch and window creation. Evaluate native 32-bit execution against a translated CPU backend using address placement, TLS, exceptions and callback re-entry as decision criteria. | A Linux process loads a small self-checking XBE, reaches a kernel export, writes a matching trace, exits and repeats with clean state. |
| Title integration | Connect the portable host services to guest execution. Start with headless output and deterministic input. Keep launcher UI work independent. | Compare probe goldens, frame captures, audio levels and repeated start/stop behavior. Then measure sustained title runs and resource counts on each host. |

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
