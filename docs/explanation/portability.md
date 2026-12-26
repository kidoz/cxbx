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
suspension, stream ownership, device requests, exception reporting, mapped
ranges and the system memory arena.

| Boundary | Shared behavior | Host responsibility |
| --- | --- | --- |
| [Guest threads](../../src/cxbx/src/hle/kernel/guest_thread_registry.h) | Track priority, suspend counts and live guest membership by ID. Reset state on ID reuse. | Resolve aliases, create and join native threads, install guest TLS and stop a running thread at a guest boundary. |
| [Mapped ranges](../../src/cxbx/src/hle/kernel/mapped_range.h) | Walk the complete byte range, check access across region boundaries and reject gaps, wraparound or stalled queries. | Translate each host mapping into a readable region and its write permission. Windows uses VirtualQuery. Linux tests supply scripted regions. |
| [System memory arena](../../include/cxbx/include/core/system_memory_arena.h) | Decide whether an existing reservation can be adopted. | Reserve and commit pages. The Windows test also exercises a live reservation. |
| Media | Convert PCM channels and YUY2 pixels, decode Xbox ADPCM and manage stream lifetimes. | Deliver samples, present frames and acquire devices. |

The runtime owns one thread registry. Callers hold its mutex across a state
change and the corresponding host operation. A self-suspending thread releases
the mutex while waiting and reacquires it before returning. Its entry must
survive that wait. Closing a duplicate handle does not retire the thread.
Only a live guest contributes to the count returned by PsQueryStatistics.

The Windows single-object wait checks that the handle belongs to the guest
and duplicates it under the handle-table lock. It releases the lock before
waiting, so a close cannot redirect the wait to a recycled host handle and
an alertable wait can deliver callbacks. The current process and thread
pseudo-handles resolve directly on the calling thread. Mutant releases use the
same publication check. Multiple-object and atomic signal-and-wait calls
still use native handles directly.

The range walker uses host-sized addresses after translation. Keep Xbox
addresses and handles 32 bits at the guest boundary. A successful query
describes the mapping at that instant. The allocation owner must keep the
memory alive for the operation that follows.

## Migration order

| Work | Implementation and ownership | Completion check |
| --- | --- | --- |
| Shared libraries and tests (implemented) | Meson selects portable production targets before loading Windows dependencies. The Linux build stops after the portable tests. | Build on Linux and Windows, exercise ID reuse and split mappings, then run Windows guest conformance. |
| Synchronization and handles | Move recursive ownership, event reset rules, timeout conversion and wait results into kernel code. Keep native waits, thread creation and handle duplication in host adapters. Preserve alertable waits and completion delivery. | Run contention, timeout, cancellation and last-handle tests on both hosts. Compare the kernel threading, object concurrency and process statistics probes on Windows. |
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
