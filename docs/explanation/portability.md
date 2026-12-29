# Cross-platform porting plan

[Explanation](README.md)

The current priority is to replace Windows-specific host services with
standard C++20 and cross-platform libraries. Keep OS calls at the boundary
where the host owns a device, process or native handle. Windows x86 provides
the reference for guest-visible behavior. The translated runner exercises a
subset of these services on both 64-bit Windows and Linux.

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
ranges, page-backed buffers, pitched copies and reservation diagnostics.

| Boundary | Shared behavior | Host responsibility |
| --- | --- | --- |
| [Guest threads](../../src/cxbx/src/hle/kernel/guest_thread_registry.h) | Track priority, suspend counts and live guest membership by ID. Reset state on ID reuse. | Resolve aliases, create and join native threads, install guest TLS and stop a running thread at a guest boundary. |
| [Dispatcher](../../src/cxbx/src/hle/kernel/guest_dispatcher.h) | Coordinate recursive locks, event and timer reset rules, semaphore counts, deadlines, cancellation and atomic wait sets. | Supply guest dispatcher headers, service I/O completion callbacks and pace native display waits. |
| [Synchronization handles](../../src/cxbx/src/hle/kernel/guest_handle_table.h) | Allocate 32-bit guest IDs, share ownership across aliases, retain private references and transfer or close handles. | Pin native resources during waits. |
| [Named objects](../../src/cxbx/src/hle/kernel/guest_sync.h) | Check semaphore limits and wait arguments. Resolve case-insensitive names, collisions and open-if aliases. | [Windows](../../src/cxbx/src/platform/win32/native_sync.cpp) uses unnamed kernel objects for guest events, semaphores and mutants. Native waits support atomic signal-and-wait, abandoned mutexes and alertable callbacks. |
| [File transfers](../../src/cxbx/src/hle/kernel/guest_file_transfer.h) | Interpret trailing separators, synchronous options, completion event flags and 4 KiB scatter/gather segments. | [Windows](../../src/cxbx/src/platform/win32/native_file.cpp) submits native file requests and waits on private events for directory and segmented I/O. Translated guests use C++ streams on both hosts. |
| [I/O completion](../../src/cxbx/src/hle/kernel/guest_completion.h) | Publish the status block, signal the event and queue the callback in order. Pass the transfer count for warnings and discard it for errors. | The native runtime retains Windows file submission and alertable APC delivery. The translated runner schedules callbacks on the issuing thread. |
| [RTL strings and locks](../../src/cxbx/src/hle/kernel/guest_rtl.h) | Track counted byte lengths, widen single bytes, replace unrepresentable UTF-16 units with `?` and maintain recursive lock counts. | Each runtime allocates strings from its guest pool. The native runtime uses recursive mutexes. The translated runner schedules ownership between guest threads. |
| [Guest virtual ranges](../../src/cxbx/src/hle/kernel/guest_virtual_range.h) | Compute page-aligned results for partial ranges within a 32-bit address space. | The [Windows adapter](../../src/cxbx/src/platform/win32/native_memory.cpp) preserves NT address selection, status codes and heap creation flags. The translated runner keeps allocations in the translated guest address space. |
| [Mapped ranges](../../src/cxbx/src/hle/kernel/mapped_range.h) | Check access across region boundaries and reject gaps, wraparound or stalled queries. | Query native mappings with `VirtualQuery` on Windows and `/proc/self/maps` on Linux. Keep translated guest addresses in the guest page table. |
| [Virtual memory](../../src/cxbx/src/hle/kernel/page_reservation.h) | Track page state, validate spans and translate offsets to host pointers. | Reserve, commit, protect, decommit and release 4 KiB pages on [Windows](../../src/cxbx/src/platform/win32/host_pages.cpp) and [Linux](../../src/cxbx/src/platform/linux/host_pages.cpp). |
| [System memory and stacks](../../src/cxbx/src/hle/kernel/system_memory.h) | Allocate guest addresses, track usage and put an inaccessible page below each kernel stack. | The Windows launcher supplies a reservation in the suspended child. The runtime can also create a fresh reservation. |
| [Software audio](../../src/cxbx/src/core/software_audio_buffer.cpp) | Decode and mix PCM and Xbox ADPCM, manage playback cursors, retain events and schedule polling. | DirectSound translates native notifications. SDL3 delivers samples in the Windows runtime. |
| [Guest storage](../../src/cxbx/src/hle/kernel/guest_drive_layout.cpp) | Prepare title and cache directories and resolve dashboard paths. | Open and retain directory handles and enforce the mapped root during native file access. |
| [Launcher](../../src/cxbx/src/frontend/launch_files.cpp) | Create staging directories, install a complete runtime copy, append logs and store preferences. | Locate the runtime module and create, monitor and stop the guest process. |
| [Input](../../src/cxbx/src/core/host_input.cpp) | Track connections and packets, translate controllers, apply keyboard and recorded input, and publish XID reports. | Windows defaults to XInput with raw device notifications. Both hosts support SDL3 gamepads. |
| [Direct3D diagnostics](../../include/cxbx/include/core/d3d_diagnostics.h) | Locate Xbox performance counters, manage event nesting and markers, and encode the 32-bit push-buffer description. Both builds use the same bitmap writer. | The native adapter accesses mapped guest data directly. The translated runner reads and writes through Unicorn. |
| [Video](../../src/cxbx/src/hle/runtime/nv2a_presentation.cpp) | Convert YUY2 pixels, select render targets, pace flips, count fields and encode BMP captures. | Read guest mappings, deliver native interrupts and create the Vulkan surface. |

The native Windows D3D path uses a steady clock for elapsed time and standard
atomics for diagnostic counts. Guest and host timings use nanoseconds internally.
Clock reads around a guest FS transition occur with the host thread environment
installed. Diagnostic lines obtain numeric process and thread IDs from the
trace adapter. Draw and texture dumps use the system temporary directory and
stream converted rows through the [shared BMP writer](../../include/cxbx/include/core/framebuffer_bitmap.h).
The Windows window procedure, native page operations, exception handling and
optional D3D9 profiling events still require Windows APIs.

## Guest thread execution

The runtime owns one thread registry. Callers hold its mutex across a state
change and the corresponding host operation. A self-suspending thread releases
the mutex while waiting and reacquires it before returning. Its entry must
survive that wait. Closing a duplicate handle does not retire the thread.
Only a live guest contributes to the count returned by PsQueryStatistics.

The [native thread adapter](../../src/cxbx/src/platform/win32/native_thread.cpp)
creates Windows workers with a 2 MiB stack reservation for both guest and
host frames. The kernel publishes a new thread's ID, initial suspend count
and handle while holding the registry mutex. The adapter also handles host
priority, affinity, APC delivery, context capture and thread exit. Normal
worker completion retires the guest and cleans up its FS state before the
host thread exits.

Both runners use the [guest thread layout](../../include/cxbx/include/core/guest_thread_environment.h)
for the entry point, two 32-bit arguments and per-thread TLS. An XBE template
is copied and zero-filled, with a self-pointer immediately before the first
16-byte-aligned variable. Without a template, an extended thread request
gets a zeroed block. The thread points to its start and FS offset 4 points
just past the end so guest startup can index backwards. With both inputs,
the native runner keeps the template layout and the translated runner
reserves room for the request and offsets FS by the requested size.

The [Windows FS adapter](../../src/cxbx/src/platform/win32/guest_tls/fs_emulation.cpp)
owns the guest thread, processor control region and TLS allocation together.
In content-swap mode it reads the live processor control region pointer to
identify the current role, even after an exception skips a switch. It restores
the host fields before removing the thread from the lookup table and releasing
the allocation. In legacy mode the KPCR fields stay installed, but the
adapter still restores the Windows thread ID during host calls. The low
byte of that ID shares the guest's interrupt level slot. The translated
runner stores these fields in guest memory.

The [suspension policy](../../include/cxbx/include/core/thread_boundary.h)
allows a native suspension to remain in effect only in executable guest
memory outside a kernel critical region. It retries up to 64 times, resuming
after each rejected context. Without a suitable boundary, the registry
records a logical suspension. Sampling and watchdog recovery share ownership
of a single capture. If recovery cancels a pending suspension, the sampler
balances it only when the host confirms it succeeded. An existing guest
suspension remains in effect.

Both runners use the [Xbox register layout](../../include/cxbx/include/core/x86_thread_context.h)
for the integer and control fields of a 32-bit context. The translated runner
saves those fields in the guest exception record and restores the edited
values while retaining the task's segment selectors. Its scheduler switches
Unicorn tasks directly. The 64-bit Windows host tests keep native pointers
at full width.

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

Native Windows x86 uses a separate publication table for files, threads and NT timers.
It supplies native duplicates, alertable waits, abandonment and completion
delivery. The translated runner uses guest IDs and a cooperative scheduler.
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

Native D3D, DirectSound, NV2A and kernel code use the same
[range and copy helpers](../../src/cxbx/src/hle/kernel/guest_memory_range.h).
A range check does not pin the pages. Exact reads use `ReadProcessMemory`
on Windows or `process_vm_readv` on Linux, always within the emulator
process. Callers discard partial copies. Pitched copies skip row padding.
Vertex reads can use the readable prefix and zero-fill missing padding.

The [page interface](../../src/cxbx/src/hle/kernel/host_pages.h) separates
standalone allocations from pages committed inside a larger reservation.
The Windows kernel uses it for contiguous RAM and I/O mappings. Freeing a
DMA alias decommits only its pages. The low RAM window keeps freed pages
committed for outstanding I/O and clears them before reuse. DirectSound
fallback locks and GPU instance buffers retain earlier allocations when
they grow. Each buffer ends with an inaccessible page.

Both backends require 4 KiB host pages. Linux uses anonymous mappings and
rejects unsupported cache and write-copy requests. The live
`host-virtual-memory` test inspects host permissions through VirtualQuery or
`/proc/self/maps` and exercises address collisions, guard pages, recommit,
concurrent allocation and teardown. The Windows `memory` guest probe also
checks the launcher handoff, memory statistics and kernel exports.

The [translated memory manager](../../src/cxbx/src/portable/guest_memory.cpp)
maps the XBE, virtual allocations, kernel stacks, contiguous RAM aliases and
device registers inside Unicorn. Each boot gets fresh mappings. Neither host
has to reserve Xbox addresses at matching locations in its own address space.

## Executable images and native faults

Both runners use the [section reference rules](../../include/cxbx/include/core/section_reference.h).
The first load restores the relocated section, and the final unload clears it.
Intermediate loads and unloads only change the reference count. A failed
content update leaves the count unchanged. Each runner updates the counters
for both section endpoints, even when they share a page.

The native [section writer](../../src/cxbx/src/hle/kernel/image_section.cpp)
checks the entire range against the loader's saved image bounds and accessible
mappings before writing. It copies the initialized bytes, zeroes the rest,
restores each region's protection and flushes the instruction cache. Windows
also verifies the allocation base. The [PE alias adapter](../../src/cxbx/src/platform/win32/image_alias.cpp)
handles requests that overlap the converted Windows executable. The translated
runner writes into Unicorn memory and invalidates the translated code cache.

The native XBE header shadow, diagnostic code page and flash aperture use
owned page reservations. The diagnostic page starts writable and becomes
readable and executable before guest entry. Flash becomes read-only after
initialization.

The Windows [native call helper](../../include/cxbx/include/win32/native_call.h)
isolates structured exception handling for routine host calls and guest
callbacks. Each caller chooses the value or action to use after a fault.
The caller also owns the guest FS transition and restores it on either
outcome. Keep cleanup outside the guarded action. The Windows
[guest entry adapter](../../src/cxbx/src/platform/win32/guest_tls/guest_entry.cpp)
sets up the worker's x86 stack and attaches the entry filter.

The [Windows exception adapter](../../src/cxbx/src/platform/win32/exception_dispatch.cpp)
owns process filter registration, stack guard handling, host stack repair and
FS transitions for instruction faults. It converts the native context into
[guest registers and an exception record](../../include/cxbx/include/core/x86_exception.h).
The [operand decoder](../../src/cxbx/src/hle/runtime/x86_memory_operand.cpp)
uses fixed-width integers for register selection, effective addresses and
condition flags. Floating-point operations borrow the interrupted thread's
x87 and FXSAVE buffers for the duration of dispatch. The adapter writes
register changes back when resuming execution. Windows retains control of
segment selectors and debug registers.

The first-chance handler checks watchpoints and breakpoints before normal
instruction handling. Both it and the entry filter try privileged operations,
port I/O, physical memory and MMIO in that order. Descriptor handling and
single-step rearming apply only to first-chance faults. The translated runner
uses the same 80-byte guest exception record and handles traps through
Unicorn.

The [dispatch fixture](../../tests/portable/dispatch.s) checks the order of
two guest handlers, both exception parameters and the caller's saved
instruction, stack and frame pointers. Its normal build runs in the Linux
guest suite. Assembling with `--defsym native=1` also exercises Windows
breakpoint handling, context capture and the Ex and Rtl raise exports.

## Software audio

The [audio engine](../../src/cxbx/src/core/audio_engine.cpp) mixes DirectSound
and MCPX into 480-frame blocks of stereo float PCM at 48 kHz. Only committed
buffer writes reach the mixer. The APU copies the current command list under
a mutex and releases it before reading guest audio.

The [SDL3 adapter](../../src/cxbx/src/platform/sdl/audio_output.cpp) queues
whole blocks on the producer thread. At each pull the callback subtracts
queued input frames from submitted frames to estimate consumption at the
previous boundary. The playback clock excludes underrun silence. A new
voice starts after already mixed blocks. DirectSound packets follow the
play cursor, while MCPX completes banks as the mixer consumes them.

SDL follows the default playback device and converts to its format.
If opening or submitting fails, or pulls stop for a second, the engine
closes the stream and retries after a second. A temporary worker renders
DirectSound and MCPX silently against a steady clock during retries.
After the first pull on the new stream the producer joins that worker
and rebases consumption onto the same timeline. A failure to initialize
SDL audio itself leaves DirectSound on its silent clock and MCPX consuming
stream banks until exit. The translated runner separately submits AC97
PCM16 and supports raw capture.

The mixer applies gain, channel routing and pitch under one buffer lock.
Stereo voices retain separate left and right sends, including crossed
assignments and both channels feeding a single mix-in. The MCPX path
recognizes the reversed front pair on the first two sends. It does not
emulate the general-purpose DSP.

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
and leaves a configured keyboard port free. Both hosts test insertion, stick
direction, triggers, rumble and removal with a virtual controller. Translated
builds without SDL3 keep the report and keyboard paths.

Native Windows x86 defaults to XInput. To use the same static SDL3 library
for audio and gamepads, enable the input option.

```powershell
meson setup build-sdl --cross-file cross/i686-windows-clang.ini -Dsdl_input=enabled
meson compile -C build-sdl
meson test -C build-sdl host-sdl-gamepad host-sdl-keyboard --print-errorlogs
```

This selects SDL3 for host gamepad discovery, polling and rumble. The
Windows launcher still uses DirectInput for legacy mappings. The runtime
retains its legacy port-one fallback when host polling finds no pad.

A [steady clock](../../include/cxbx/include/core/display_clock.h) supplies
both vertical blank deadlines and field counts. Late callbacks skip elapsed
fields. The native runtime handles guest TLS transitions, the display ISR and the
Windows message pump. The Linux presentation tests use a recording backend.
For a guest-provided framebuffer the translated runner can also present a streaming
texture through SDL3. The host can select SDL's Vulkan renderer.

## Runtime settings and clocks

The [environment adapter](../../src/cxbx/src/platform/environment.cpp)
reads live process settings on Windows, where the generated guest can have
an older CRT snapshot. Other hosts use the C++ standard library. The title
profile supplies the default for `CXBX_SUSPEND_LOGICAL`. An explicit `0`
or `1` overrides it without modifying the process environment.

The [profile clock](../../include/cxbx/include/core/profile_clock.h) supplies
monotonic nanoseconds for host measurements, wrapping millisecond counters
for input sequences and the 733,333,333 Hz XAPI performance counter.
Diagnostic messages use the same host thread ID as the trace recorder.
The native runtime uses Windows thread IDs for ownership, suspension and APC delivery.

[Kernel timing](../../src/cxbx/src/hle/kernel/guest_clock.h) uses a session
steady clock for elapsed time, the 3,375,000 Hz counter and the millisecond
tick count. Absolute timestamps count 100 ns units since 1601. Both runners
use the same queue for Xbox kernel timers. Arming a timer replaces its
deadline, callback and period together. Expiry signals waiters even when
there is no callback. A periodic timer rearms before its callback runs, so
the callback can cancel the next tick. The native worker sleeps until the
next deadline or maintenance tick and wakes on rearm. The translated runner
checks timers between CPU slices. Windows NT timer handles still use the
[native adapter](../../src/cxbx/src/platform/win32/native_timer.cpp) for
waits and APC delivery.

[Guest interrupts](../../src/cxbx/src/hle/kernel/guest_interrupt.h) share
vector mapping, connection rules and a FIFO for deferred procedure calls
(DPCs). Each Windows worker drains its own work after returning below
dispatch level. The translated CPU has one queue. A DPC runs at IRQL 2
and can enqueue more work without recursively dispatching it. Windows
serializes interrupt delivery, disconnection and `KeSynchronizeExecution`
on each interrupt line. The worker releases the line before draining DPCs.
The timer and DPC queues also release their locks before calling guest code.

The [socket adapter](../../src/cxbx/src/platform/host_sockets.cpp) maps IPv4
socket creation, binding, listening, nonblocking mode and available-byte
queries to Winsock or POSIX. The Windows XOnline hooks use it. Both hosts
test TCP and UDP on loopback. Translated guest imports do not yet reach XOnline.

## Translated guest execution

[Build the runner](../../README.md#translated-xbe-runner) with
`-Dportable_guest=enabled`. The default builds have no Unicorn dependency.
On Windows this option selects a separate x64 executable. It skips the
native x86 runtime, PE launcher, DirectX SDK and Xbox SDK build steps.
Use pkg-config or point `-Dunicorn_root` at a directory containing
`include/unicorn` and `lib`. Relative paths start at the project root.
The native Windows build remains the reference for title compatibility.

The [image loader](../../src/cxbx/src/portable/guest_image.cpp) uses the
same packed headers as the Windows converter. Xbox addresses and UTF-16
code units keep their original widths on both hosts. The loader copies
the headers and sections, zero-fills virtual tails and resolves retail or
debug entry and import addresses.

The [session](../../src/cxbx/src/portable/guest_session.cpp) runs the guest
in Unicorn's 32-bit x86 mode. A fresh CPU, file table, PCI bus, memory
mappings and optional SDL devices belong to each invocation. The runner
requires firmware action 2 for success. The instruction budget starts at
50 million and rises to 250 million when PFIFO uses a pushbuffer in contiguous
guest memory. Graphics startup can clear several megabytes one byte at a time.
The five-second time limit applies in both cases. The runner checks these
limits at scheduling boundaries. Use a dedicated test directory and trusted inputs.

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
| [NV2A](../../src/cxbx/src/portable/guest_gpu.cpp) | Boot registers, interrupts, display registers, RAMIN, RAMHT lookup, PFIFO DMA packet decoding, object binding, semaphore release, report writes, surface copies and software drawing. |
| Display and devices | PCI configuration, NVNET registers, OHCI transfers, controller reports, basic APU registers and AC97 PCM output. Display mode accepts a 640 by 480 frame, pitch 2,560 and format 0x12. |
| Other services | Bounded debug output with common string and integer formats, ANSI strings, hardware and version data, console settings, SHA-1, clocks and delays. |

The [software renderer](../../src/cxbx/src/hw/nv2a/nv2a_software.cpp) reads
vertex arrays, indices, inline data and immediate attributes. It uses shared
PGRAPH state and CPU vertex shader execution. Triangle lists, strips, fans,
quads and convex polygons can draw into a 32-bit color buffer with Z16 or
Z24S8 depth. The renderer supports masked clears, depth and stencil tests,
blending, a subset of register combiners and filtered 2D textures. The GPU
adapter bounds each surface by its guest allocation and DMA range. A display
start write selects the frame to capture or show at the next scheduling
boundary. SDL3 handles presentation, including optional Vulkan output.

The [translated D3D adapter](../../src/cxbx/src/portable/guest_d3d.cpp)
uses a [build-time subset](../../tools/oovpa/portable_d3d.py) of the native
signature tables. It requires the corresponding XBE library version and a
unique match in executable sections. Retail D3D8 5849 retains guest device
initialization and command encoding. The adapter handles selected state,
tiles and pixel shader lifetime. D3D8D and D3D8I 5849 have separate handlers
for instrumentation and 640 by 480 color clears. The 4627 subset covers
MakeSpace only. Unmatched routines continue executing guest code.

The [shared OHCI controller](../../src/cxbx/src/hle/runtime/usb_ohci.cpp)
uses pinned buffers in the native runtime and guest memory in the translated
runner. It resets before each translated run. The [AC97 model](../../include/cxbx/include/core/ac97.h)
advances descriptors every five milliseconds. The translated output adapter
reads guest PCM descriptors and submits signed little-endian 16-bit stereo
at 48 kHz to SDL3 or a raw capture file.

An asynchronous file handle with an event or APC can return
`STATUS_PENDING`. A [C++ worker](../../src/cxbx/src/portable/guest_io.cpp) transfers host bytes. The emulation thread
copies the result to guest memory, updates the status block and signals the
event. An alertable wait delivers the APC on the issuing guest thread. One host
transfer may be outstanding per session. A later file call drains it before
accessing the file table. Requests without an event or APC run synchronously.

### Verification and remaining work

The [guest fixtures](../../tests/portable) assemble without an Xbox SDK.
Each runs twice in one process. The storage test checks file contents,
flagged completion events and every captured pixel. The
[synchronization fixture](../../tests/portable/file_sync.s) checks counted
names, automatic reset, semaphore limits and wait-all. It also checks that
lookup by name and handle returns the same object and that a pointer can
reopen the event after the last handle closes. The [RTL fixture](../../tests/portable/rtl.s)
exercises allocated and truncated conversions, recursive locking and a
two-byte virtual memory request across a page boundary. The
[host RTL test](../../tests/host/guest_rtl.cpp) also exercises concurrent heap
tracking and checks the native adapter on 32-bit Windows.

The graphics test binds a Kelvin object, submits
an inline triangle through PFIFO and checks every pixel of the scanout,
including the shared-edge coverage rule. The device test verifies a controller report delivered
by DMA and compares the captured audio bytes. The kernel and object fixtures
exercise timer expiry, completion packets, callback order and object lifetime.
The [deferred work fixture](../../tests/portable/deferred.s) checks
interrupt synchronization, FIFO order, nested enqueue, cancellation from
a periodic callback and notification timer waits without a callback.
The virtual memory fixture checks page boundaries, decommit and zero-fill.

For prebuilt conformance probes, use the [comparison command](../../tools/xtest/portable.py).
It runs each XBE with a fresh data directory, checks the file trace against
the DbgPrint mirror and compares the normalized result with the Windows
text golden. Use `--jobs 4` to run four isolated processes concurrently.
The command reports a missing baseline separately. For a probe with one
image golden it also captures the scanout and applies the same channel and
pixel tolerances as the native Windows runner. Multiple frame captures and audio
goldens still require the native Windows runner.

The optional `--overlay` flag directs title-drive writes into the `D`
subdirectory of `--data`. Reads prefer the copy. A deleted copy can expose
the original again. Use an empty, separate directory for each independent run.
Set `CXBX_PORTABLE_TRACE=1` to log kernel calls and GPU activity on standard error.

The XDK smoke probe reaches startup, file write, readback and shutdown on
both hosts. General game startup requires native Windows x86. Remaining work
includes file object references, I/O request packets, cancellation, collided
exception unwinds, additional file controls and XOnline services.
Other gaps include non-kernel imports, broader XDK library coverage, full APU voices
and a portable graphical launcher. Rendering still needs broader texture
support (including cube, volume and shadow sampling), additional combiner
operations and the native Vulkan drawing path.

## Migration order

| Work | Implementation and ownership | Completion check |
| --- | --- | --- |
| Shared libraries and tests (implemented) | Meson selects portable production targets before loading Windows dependencies. Translated execution is opt-in on Linux and Windows x64. | Build on Linux and Windows, exercise ID reuse and split mappings, then run Windows guest conformance. |
| Synchronization and handles (shared core implemented) | Use the shared Ke dispatcher and guest synchronization IDs. Retain the Windows adapter for native objects and I/O delivery. | Run contention, timeout, cancellation and last-handle tests on both hosts. Compare the kernel threading, object concurrency and process statistics probes on Windows. |
| Guest address space (system memory and kernel stacks implemented) | Use per-session reservations with explicit ownership. Extend the mapping model to NT allocations, the XBE image and hardware ranges as headless execution needs them. | Run live mapping tests on both hosts and the memory probe on Windows. |
| Host services (in progress) | The shared code handles software audio, launch files, launcher preferences, guest drive layout, controller translation and presentation timing. Device settings use a portable file. The translated runner supports guest file transfers, completion callbacks and optional SDL3 display and audio output. Windows x86 retains native NT and process adapters. | Run production host tests on both systems. Compare Windows guest results, including captured audio and repeated start and stop. |
| Headless guest execution (probe support) | Expand device requests, exception unwinding and title startup beyond the XDK smoke probe. Keep Windows PE launch separate. | Compare the same XBE trace on both systems and repeat in one process on each host. Add a guest test for each new export. |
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
