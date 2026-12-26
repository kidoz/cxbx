# Inspect an NV2A capture offline

[How-to guides](README.md)

Use this guide to inspect reconstructed draw state and determine whether a
capture's scanouts can be reproduced by the offline pixel renderer.

Prerequisites: Python 3.15 or later with uv and a completed `.nv2acap` bundle.
[Capture and validate a bundle](capture-nv2a.md) first. Run commands from the
repository root and replace the example capture path with your own.

## Inspect PGRAPH state checkpoints

```powershell
uv run python tools/nv2a_capture.py pgraph frame00000.nv2acap
uv run python tools/nv2a_capture.py pgraph frame00000.nv2acap --json
```

The text report gives method and checkpoint counts and the final state CRC.
Use the JSON report to inspect individual draw, clear, and present checkpoints
and relate their frame and source indices to the recorded execution.

A single-input PGRAPH replay exits `0` when valid and `2` when the capture is
invalid. See the [PGRAPH replay contract](../reference/nv2a-capture.md#replay-pgraph-state)
for the state represented by each checkpoint. To find a checkpoint that changed
between runs, use [Compare NV2A captures](compare-nv2a-captures.md).

## Check independently replayed pixels

```powershell
uv run python tools/nv2a_capture.py pixels frame00000.nv2acap
uv run python tools/nv2a_capture.py pixels frame00000.nv2acap --json
```

Inspect coverage and actual versus expected CRCs for every scanout. If the
report is `PARTIAL`, inspect its unsupported checkpoints and observation
conflicts before treating a CRC difference as a renderer regression.

`PASS` with exit `0` requires complete independently produced output and
matching scanout CRCs. `PARTIAL` exits `1`; corrupt input exits `2`. See the
[pixel replay contract](../reference/nv2a-capture.md#replay-deterministic-pixels)
and [supported boundary](../reference/nv2a-capture.md#current-boundary) for the
operations that can be replayed.

## Check a late GPU display transfer

For a dashboard-style full-screen triangle, select a frame and draw with
`CXBX_NV2A_DUMP_FRAMES` and `CXBX_NV2A_DUMP_DRAWS`. Both ranges exclude the
upper bound. Use `--dump-frames` with `tools/run_title.py` to retain the files
and enable `CXBX_NV2A_CRC=1` to log the displayed image checksum.

```powershell
uv run python tools/run_title.py path/to/default.xbe --profile raw --seconds 15 --dump-frames --env CXBX_NV2A_DUMP_FRAMES=222:224 --env CXBX_NV2A_DUMP_DRAWS=0:1 --env CXBX_NV2A_CRC=1
uv run python tools/nv2a/resolve.py path/to/frames/cxbx_nv2a_draw/f00222_d0000.txt
```

The checker uses the raster vertices and the separate `_source.bmp` texture
dump to render a textured triangle. It then compares the result with the
GPU output BMP. Compare `expected_crc32` from that BMP with the same frame's hexadecimal
`NVCRC` value to check whether that draw reached the display unchanged.
This tests the final transfer from a captured scene. It does not reconstruct
the draws that generated the scene.

The dashboard's 1280×960 scene uses a centered bilinear tap to approximate
its convolution filter when reducing to 640×480. For the matching oversized
triangle the checker computes the four-sample mean directly. It rounds exact
halves down for the strict CRC comparison. `channels_outside_rounding` counts
channels that disagree even after allowing either nearest integer for ties.
An exact mismatch still returns 1.

Only the texture RGB and diffuse alpha pass with a passthrough final combiner,
no blending and no alpha, depth or stencil tests is accepted. The checker
returns 0 for a complete match, 1 for differing or missing pixels, and 2
for invalid inputs or unsupported state.

## Replay a dashboard scene from the first GPU draw

The Vulkan replay executable uses a separate local `.gpu` trace. Build the
Windows host tests with Vulkan enabled. Supply a dashboard XBE and its
matching system directory. Use a new output path on every run. A 220-frame
capture can take several GiB, and the recorder stops at 4 GiB.

```powershell
$trace = Join-Path $PWD 'build/dashboard.gpu'
uv run python tools/run_title.py path/to/xboxdash.xbe --exe build/src/cxbx/cxbx.exe --profile raw --isolated-data --seconds 15 --env "CXBX_SYSTEM_PARTITION=$((Resolve-Path path/to/system).Path)" --env CXBX_KEYBOARD_PAD=1 --env "CXBX_INPUT_STATE_SEQUENCE=0@0;3200@0,255;3350@0" --env "CXBX_NV2A_GPU_TRACE=$trace" --env CXBX_NV2A_GPU_FRAME=220
& .\build\tests\host\nv2a_gpu_replay.exe $trace
```

The input sequence presses A after 3.2 seconds to dismiss the notice. Menu
timing varies by machine. Check the screenshots and look for
`NVGPU| trace complete frame=220` in the run log. The selected frame is
inclusive. Keep the trace private because it contains title data.

GPU5 adds the surface clip rectangle to every draw. Replay rejects an empty
rectangle or one outside the recorded target. Earlier versions use the full
target. GPU4 stores per-draw stencil state, decoded vertex registers or fixed-function
inputs, transform state, shader instructions and constants. The fixed-function
input includes the diffuse color after lighting. Replay recalculates transforms
and fog, projects texture coordinates and assembles primitives. It checks the
packed vertex CRC before each draw. A match therefore checks the submitted
colors but cannot independently verify the lighting calculation.

GPU3 traces predate stencil capture and use their original fog rules for
vertex checksums. GPU2 traces supply packed vertices directly and report
`legacy=1`. Record a new trace to investigate stencil or radial fog.

Replay starts with a black 640×480 display and submits the clears, generated
vertices, indices, textures and draw state to a fresh Vulkan renderer.
The display triangle samples the reconstructed 1280×960 render
target. The trace omits the scene image. Each display checksum must match.
The verifier reads the final reference image only after rendering and
compares every pixel with opaque scanout alpha. A mismatch, incomplete
stream or unsupported input returns a nonzero exit code.

This checks reproducibility on the same renderer and driver. It excludes
guest CPU execution, vertex fetching from guest memory and physical console
comparisons. The separate `.nv2acap` checks cover PFIFO submission.
Use the separate display-transfer check above for an independent calculation
of the final sampling step.

## Check dashboard preferences across launches

Use the same writable `--data-root` for two dashboard launches. Change the
language in Settings, exit, then reopen the dashboard without controller
input. The selected language and notice flags should survive. A different
empty data root should start with the defaults.

The dashboard stores time zone, language, video, audio and miscellaneous
flags in `dashboard.prefs` under the title data root. Other titles keep
their in-memory defaults. The file excludes parental controls, network
configuration and factory data. A failed write is reported to the host
while the setting remains available for the current session.
