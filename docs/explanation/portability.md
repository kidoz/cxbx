# Cross-platform porting plan

[Explanation](README.md)

The current priority is to replace Windows-specific host services with
standard C++20 and cross-platform libraries. Keep OS calls at the boundary
where the host owns a device, process or native handle. Windows x86 provides
the reference for guest-visible behavior. The optional Linux runner exercises
a limited set of these services from translated x86 code.

## What builds today

The [Linux build](../../README.md#portable-host-tests-on-linux) compiles the
guest thread registry, virtual memory manager, PCM converter, Xbox ADPCM
decoder, software mixer, playback buffers, APU output, voice model, YUY2
converter, NV2A presentation, PCI configuration, PFIFO, PGRAPH state,
CPU rasterization, shader translation, USB reports, AC97 DMA, sockets, console
settings, runtime options, guest drive layout and launcher file services.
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
| [Guest storage](../../src/cxbx/src/hle/kernel/guest_drive_layout.cpp) | Prepare title and cache directories and resolve dashboard paths. | Open and retain directory handles and enforce the mapped root during native file access. |
| [Launcher](../../src/cxbx/src/frontend/launch_files.cpp) | Create staging directories, install a complete runtime copy, append logs and store preferences. | Locate the runtime module and create, monitor and stop the guest process. |
| [Input](../../src/cxbx/src/core/host_input.cpp) | Track connections and packets, translate controllers, apply keyboard and recorded input, and publish XID reports. | XInput and raw device notifications on Windows. Optional SDL3 gamepads on Linux. |
| [Video](../../src/cxbx/src/hle/runtime/nv2a_presentation.cpp) | Convert YUY2 pixels, select render targets, pace flips, count fields and encode BMP captures. | Read guest mappings, deliver native interrupts and create the Vulkan surface. |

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

Windows uses a separate publication table for files, threads and NT timers.
It supplies native duplicates, alertable waits, abandonment and completion
delivery. The Linux runner uses guest IDs and a cooperative scheduler.
Single, multiple and atomic signal-and-wait calls can retain objects across
handle closure. Names hold weak references, so closing the last handle and
dropping the last object reference releases the name.

## Guest address space

Each native Windows guest process owns a 512 MiB system memory arena at Xbox addresses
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

The translated Linux runner maps the XBE, virtual allocations, kernel stacks,
contiguous RAM aliases and device registers inside Unicorn. These mappings
belong to one boot and are independent of the native Windows address space.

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

## Input and display

The [gamepad interface](../../src/cxbx/src/platform/gamepad_backend.h)
receives serialized requests for discovery, polling and rumble. The SDL3
adapter keeps existing port assignments when another controller disconnects
and leaves a configured keyboard port free. Linux tests attach a virtual
controller and check insertion, stick direction, triggers, rumble and removal.
Without SDL3 the same report and keyboard paths run with no physical devices.

A [steady clock](../../include/cxbx/include/core/display_clock.h) supplies
both vertical blank deadlines and field counts. Late callbacks skip elapsed
fields. Windows still handles guest TLS transitions, the display ISR and the
window message pump. The Linux presentation tests use a recording backend.
For a guest-provided framebuffer the Linux runner can also present a streaming
texture through SDL3. The host can select SDL's Vulkan renderer.

[Kernel timing](../../src/cxbx/src/hle/kernel/guest_clock.h) uses a session
steady clock for elapsed time, the 3,375,000 Hz counter and the millisecond
tick count. Absolute timestamps count 100 ns units since 1601. The native
timer worker takes a pending callback under a standard mutex, then releases
the lock before running any guest code. The translated runner refreshes the
time exports between CPU slices.

The [socket adapter](../../src/cxbx/src/platform/host_sockets.cpp) maps IPv4
socket creation, binding, listening, nonblocking mode and available-byte
queries to Winsock or POSIX. The Windows XOnline hooks use it. Both hosts
test TCP and UDP on loopback. Linux guest imports do not yet reach XOnline.

## Experimental Linux guest execution

[Build the runner](../../README.md#experimental-linux-xbe-runner) with
`-Dportable_guest=enabled`. The default Linux build has no Unicorn dependency.
The [image loader](../../src/cxbx/src/portable/guest_image.cpp) uses the
same packed headers as the Windows converter. Xbox addresses and UTF-16
code units keep their original widths on 64-bit Linux. The loader copies
the headers and sections, zero-fills virtual tails and resolves retail or
debug entry and import addresses.

The [session](../../src/cxbx/src/portable/guest_session.cpp) runs the guest
in Unicorn's 32-bit x86 mode. A fresh CPU, file table, PCI bus, memory
mappings and optional SDL devices belong to each invocation. The runner
requires firmware action 2 for success. It stops at a budget of fifty million
instructions or five seconds, checked at scheduling boundaries. Use a
dedicated test directory and trusted inputs.

### Guest services

The runner resolves 186 kernel imports, including data symbols. This counts
loader support. Some services implement only the operations used by the
probes. The native Windows emulator retains its full export table. An unknown
ordinal stops loading before execution.

| Area | Translated execution |
| --- | --- |
| [Threads](../../src/cxbx/src/portable/guest_threads.cpp) | Up to 64 thread creations including the main thread. Separate CPU contexts, stacks, FS descriptors, KPCR and thread data. TLS templates and zero-fill up to 512 KiB, process and thread callbacks, floating-point state, suspended startup and termination. |
| Synchronization | Scheduling at kernel calls and every 50,000 instructions. Alertable waits, nested user APCs, atomic signal and wait, recursive mutants, critical sections, dispatcher timers and deferred procedure calls. |
| [Objects](../../src/cxbx/src/portable/guest_objects.cpp) | Named events, semaphores, mutants, directories and timers. Handle duplication, references by name, pointer and handle, timer APCs and explicitly posted completion packets. |
| [Exceptions](../../src/cxbx/src/portable/guest_exceptions.cpp) | Invoke nested x86 handlers for breakpoints, invalid instructions, integer division traps and explicit raises. Follow the FS chain on continue-search and resume from the edited integer and control context on continue-execution. Basic unwinding calls cleanup handlers up to the target registration. |
| [Memory](../../src/cxbx/src/portable/guest_memory.cpp) | Reserve, commit, protect, decommit and release 4 KiB pages within 64 MiB starting at 0x10000000. Separate pool and system allocations, kernel stacks with guard pages, and DMA page locks. Contiguous allocations have cached and shadow aliases. With `--repeat`, only pages marked persistent survive in RAM, along with launch and saved display pointers into those pages. Section reloads restore the relocated image. |
| [Files](../../src/cxbx/src/portable/guest_io.cpp) | Transfers up to 16 MiB, scatter/gather, flush, directory enumeration, links, disk geometry and deletion on final close. Data and caches use the directory supplied by `--data`. The XBE directory stays read-only. |
| [Interrupts](../../src/cxbx/src/portable/guest_interrupts.cpp) | Guest handlers and deferred procedure calls run on the translated CPU. The scheduler polls devices while threads sleep. The display model generates vertical blank at about 60 Hz. Interrupt synchronization raises and restores the current IRQL. |
| [NV2A](../../src/cxbx/src/portable/guest_gpu.cpp) | Boot registers, interrupts, display registers, RAMIN, RAMHT lookup, PFIFO DMA packet decoding, object binding, semaphore release and report writes. |
| Display and devices | PCI configuration, NVNET registers, OHCI transfers, controller reports, basic APU registers and AC97 PCM output. Display mode accepts a 640 by 480 frame, pitch 2,560 and format 0x12. |
| Other services | Bounded debug output with common string and integer formats, ANSI strings, hardware and version data, console settings, SHA-1, clocks and delays. |

The [shared OHCI controller](../../src/cxbx/src/hle/runtime/usb_ohci.cpp)
uses native pinned buffers on Windows and translated memory on Linux. It
resets before a new Linux run. The [AC97 model](../../include/cxbx/include/core/ac97.h)
advances descriptors every five milliseconds. The Linux output adapter
reads guest PCM descriptors and submits signed little-endian 16-bit stereo
at 48 kHz to SDL3 or a raw capture file.

An asynchronous file handle with an event or APC can return
`STATUS_PENDING`. A C++ worker transfers host bytes. The emulation thread
copies the result to guest memory, updates the status block and signals the
event. An alertable wait delivers the APC on the issuing thread. One host
transfer may be outstanding per session. A later file call drains it before
accessing the file table. Requests without an event or APC run synchronously.

### Verification and remaining work

The [guest fixtures](../../tests/portable) assemble without an Xbox SDK.
Each runs twice in one process. The storage test checks file contents and
every captured pixel. The device test verifies a controller report delivered
by DMA and compares the captured audio bytes. The kernel and object fixtures
exercise timer expiry, completion packets, callback order and object lifetime.
The virtual memory fixture checks page boundaries, decommit and zero-fill.

For prebuilt conformance probes, use the [comparison command](../../tools/xtest/portable.py).
It runs each XBE with a fresh data directory, checks the file trace against
the DbgPrint mirror and compares the normalized result with the Windows
text golden. Use `--jobs 4` to run four isolated processes concurrently.
The command reports a missing baseline separately. Image and audio
goldens still use the Windows conformance runner.

The optional `--overlay` flag directs title-drive writes into the `D`
subdirectory of `--data`. Reads prefer the copy. A deleted copy can expose
the original again. Use an empty, separate directory for each independent run.
Set `CXBX_PORTABLE_TRACE=1` to log guest kernel calls on standard error.

The XDK smoke probe reaches startup, file write, readback and shutdown on
Linux. General game startup remains Windows-only. Remaining kernel work
includes file object references, I/O request packets, cancellation, collided
exception unwinds, additional file controls and XOnline services.
Other gaps include non-kernel imports, XDK library hooks, rendering from
NV2A draw commands, full APU voices and a portable graphical launcher.
Displaying a supplied framebuffer through SDL3 exercises presentation only.

## Migration order

| Work | Implementation and ownership | Completion check |
| --- | --- | --- |
| Shared libraries and tests (implemented) | Meson selects portable production targets before loading Windows dependencies. Guest execution is opt-in on Linux. | Build on Linux and Windows, exercise ID reuse and split mappings, then run Windows guest conformance. |
| Synchronization and handles (shared core implemented) | Use the shared Ke dispatcher and guest synchronization IDs. Retain the Windows adapter for native objects and I/O delivery. | Run contention, timeout, cancellation and last-handle tests on both hosts. Compare the kernel threading, object concurrency and process statistics probes on Windows. |
| Guest address space (system memory and kernel stacks implemented) | Use per-session reservations with explicit ownership. Extend the mapping model to NT allocations, the XBE image and hardware ranges as headless execution needs them. | Run live mapping tests on both hosts and the memory probe on Windows. |
| Host services (in progress) | The shared code handles software audio, launch files, launcher preferences, guest drive layout, controller translation and presentation timing. Device settings use a portable file. Linux supports guest file transfers, completion callbacks and optional SDL3 display and audio output. Windows retains native NT and process adapters. | Run production host tests on both systems. Compare Windows guest results, including captured audio and repeated start and stop. |
| Headless guest execution (probe support) | Expand device requests, exception unwinding and title startup beyond the XDK smoke probe. Keep Windows PE launch separate. | Compare the same XBE trace on both systems and repeat in one Linux process. Add a guest test for each new export. |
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
