# Title-debugging design

[Explanation](README.md)

Title bring-up should answer three questions without manually reading a large
log or opening every screenshot:

1. Did the guest start and remain alive?
2. Did it produce a meaningful client frame?
3. Which frame or draw first diverged from a known-good run?

The low-level pieces already exist: structured traces, `NVCRC|` frame hashes,
`NVDRAW|` draw indices, state sidecars, method coverage, XDK probes, and OOVPA
analysis. The missing layer was a stable manifest joining those artifacts into
one machine-readable title-run result.

## Implemented evidence and replay

The [title-run manifest](../reference/title-run.md) joins startup, image,
fault, and draw evidence. [Capture replay](../reference/nv2a-capture.md)
compares PFIFO commands, PGRAPH checkpoints, and a bounded set of pixel
operations without booting the title. Its reference defines the supported
boundary and exit codes.

The [title comparison workflow](../how-to/compare-title-runs.md) adds
repeatable scenarios and offline comparisons. It checks image identity,
settings and progress before interpreting frame or timing differences.
Historical runs with missing provenance can still supply diagnostic evidence.

## Shortening the path to playable games

The expensive part of reproducing a late failure is often getting back to
the scene. Keep a single reviewed input plan. During development,
[select the affected scenarios](../how-to/compare-title-runs.md#retest-a-small-part-of-a-plan)
and keep all their repeats. This saves launches while preserving the
evidence needed to spot intermittent failures. The full plan still covers
interactions outside the selected code path.

On 2026-12-25, one Windows comparison of the
[shared probe plan](../../tools/regression.example.toml) took 108.0 seconds
for 24 probes and 72 attempts. Selecting `d3d-render-to-texture` and
`d3d-rt-copyrects` took 5.1 seconds for six attempts. Both used the same
emulator binaries and baseline. All selected attempts matched. These are
single wall-clock samples including launch and comparison. The saving comes
from skipping 66 launches and says nothing about game frame rates.

The [compatibility reports](../reference/compatibility.md) suggest three
investigations. Reproduce each symptom on the current build before assigning
a cause.

| Priority | Investigation | Evidence that would justify the change |
|---|---|---|
| 1. Arena effects | Soul Calibur 2 now shows textured fighters. Check shadows and reflections in different arenas with the [Arcade replay](../../tools/soul_calibur_arcade.example.toml). | Compare stencil writes and the subsequent blend, then inspect generated texture coordinates on reflective surfaces. Check both stages visually because the arena can change between runs. |
| 2. Intermittent startup | Shadow the Hedgehog sometimes failed during loading; fourteen of fourteen launches on 2026-12-29 started without it. [Group repeated runs](../how-to/compare-title-runs.md#group-failures-across-games) by build, route and first missed checkpoint. Separate isolated runs from runs sharing a host with another guest. | Check input, movie frames and startup faults separately. A single successful run cannot establish reliability, and a clean sample alone does not identify the cause. Its save round trip is now verified, so persistence no longer needs a paired run here. |
| 3. Persistence | Several reports end after one race or fight. Run [paired save and reload scenarios](../how-to/compare-title-runs.md#verify-a-save-across-two-launches) with a fresh private data directory per pair. | Load the saved progress in a new guest process and verify a changed in-game value. A successful file write alone cannot establish that the game can resume. |

The Soul Calibur 2 disc warning illustrates why the first error matters.
File reads completed, but the game reported an audio playback failure.
Check the free voice count before and after the fight, whether the guest
acknowledges idle voices, and whether the audio fence completes. A later
stall with free voices required inspecting the Windows thread IDs during
exception dispatch. These failures looked similar from the controller.

Track time to reproduce, time to verify a fix, and the furthest reviewed
milestone on the same route. For a full-playthrough claim, record completion
of the main mode, any blocking defects, save and reload where supported,
and observations of input, rendering, sound and sustained frame times.
Keep optional modes and untested routes explicit. This follows the emphasis
on reachable content and known issues in [xemu's testing guide](https://xemu.app/docs/testing/).

For graphics failures, first check whether the existing NV2A capture
reproduces the defect. If it does, repeat that short capture between edits
and return to the game for confirmation. [PCSX2's GS runner](https://github.com/PCSX2/pcsx2/blob/master/pcsx2-gsrunner/Main.cpp)
supports repeated dump playback and selective frame and draw output.
For raw Xbox GPU behavior, [nxdk_pgraph_tests](https://github.com/abaire/nxdk_pgraph_tests)
provides focused tests with Xbox hardware results. A matching CXBX replay
checks repeatability. A hardware comparison can also test correctness when
the command sequence and initial state agree.

## Host trace analysis

The native recorder already captures typed arguments and local sequence
numbers. The [trace report](../how-to/inspect-host-traces.md) reuses the
generated registry and decodes continuation groups before selecting a window.
Both the full decoder and the report validate producer order before merging
timestamps for display. The report retains aggregate counts, selected
highlights and a bounded window. Formatting takes place offline, so enabling
the report adds no work to the emulator's event producers.

This design follows [QEMU's use of generated event definitions for offline
analysis](https://www.qemu.org/docs/master/devel/tracing.html) and draws on
[apitrace's call trimming and trace comparisons](https://github.com/apitrace/apitrace/blob/master/docs/USAGE.markdown).
CXBX compares one selected producer at a time because draining multiple
threads can change the order of unrelated events. The first changed argument
provides a location for a debugger or a smaller conformance probe.

[Tracing a wait back to its signal](wait-tracing.md) shows where this
comparison can miss a guest failure and how to identify the operation
responsible for a change in wait behavior.

## Further development

### State diffs at the first divergent draw

The [PGRAPH comparison](../reference/nv2a-capture.md) now reports changed
methods and state words at the first differing checkpoint. Use the first
changed word to narrow the investigation. Further decoding could identify
the affected surface, viewport, vertex program, constant, texture format
or combiner equation.

### Golden XDK probes

Use official-XDK probes for isolated texture, shader, clipping, input, and
audio semantics. Title traces should discover missing cases; probes should own
the permanent regression contract.

## External precedents

- xemu exposes named NV2A method, DMA, surface lifecycle, and flip trace events:
  <https://github.com/xemu-project/xemu/blob/master/hw/xbox/nv2a/trace-events>
- apitrace supports trimmed call sets, per-draw snapshots, state diffs, image
  regression testing, and automated Git bisection:
  <https://github.com/apitrace/apitrace/blob/master/docs/USAGE.markdown>
- RenderDoc exposes capture replay through a Python controller, demonstrating
  why an offline replay object is more useful than screenshots alone:
  <https://github.com/baldurk/renderdoc/blob/v1.x/docs/python_api/examples/renderdoc_intro.py>
- Dolphin's FIFO Player records and replays a bounded GPU command stream for
  graphics debugging:
  <https://github.com/dolphin-emu/dolphin/wiki/FIFO-Player-Overview>

Direct RenderDoc integration is not the first priority for the raw NV2A path:
the software rasterizer does not issue a one-to-one host graphics API draw for
each guest method. A guest-level pushbuffer replay bundle preserves the state
that CXBX actually needs to debug.
