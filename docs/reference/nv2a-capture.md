# NV2A capture and replay reference

[Reference](README.md)

CXBX can record a bounded raw-NV2A frame bundle and replay its PFIFO packet
control flow without booting the title again. The bundle joins the evidence that
was previously spread across logs, draw dumps, and guest memory:

- PFIFO state at the beginning of every pusher run;
- every fetched command word and its guest address;
- every normalized method dispatch;
- the RAMIN object/DMA snapshot;
- exact successful guest-memory reads made while processing the frame;
- normalized scanout pixels and their expected CRC32.

For procedures, use [capture and validation](../how-to/capture-nv2a.md),
[comparison between runs](../how-to/compare-nv2a-captures.md), or
[offline state and pixel inspection](../how-to/inspect-nv2a-capture.md).

## Capture controls

`FRAME` is zero-based. A capture includes GPU activity from reset through that
frame, rather than starting at the selected frame, so persistent PGRAPH state is
not missing. The runner does not honor `--until-visible` until the requested
capture has a complete footer.

| Variable | Meaning |
|---|---|
| `CXBX_NV2A_CAPTURE=<path>` | Enable capture and write the bundle to this path. |
| `CXBX_NV2A_CAPTURE_FRAME=<n>` | Complete after zero-based frame `n`; default `0`. |
| `CXBX_NV2A_CAPTURE_LIMIT_MB=<n>` | Bound output to 64-1024 MiB; default 256 MiB. |

Capture is disabled unless `CXBX_NV2A_CAPTURE` is set. Reaching the byte limit
marks the footer as truncated; replay rejects it unless explicitly allowed.

## Replay and validate

Replay checks:

1. Header, record sizes, byte limit, and completion footer.
2. CRC32 of every RAMIN, memory, and scanout payload.
3. PFIFO `GET` progression through increasing/non-increasing packets, jumps,
   calls, and returns.
4. Exact equality between replayed and runtime-observed method dispatches.
5. Equality between the final scanout CRC and footer CRC.

The command exits nonzero on corruption or divergence, so it can be used as a
focused regression predicate.

## Compare captures

Comparison validates and replays both inputs before comparing them. It reports
the first divergence in the complete record stream and independently for PFIFO
runs, fetched words, methods, memory observations, RAMIN, scanouts, and the
completion footer.

Host allocations can move between processes. The default comparison therefore
uses pusher addresses relative to each run's base, normalizes embedded jump/call
targets, and ignores absolute memory and scanout addresses. Method data,
non-control command words, PFIFO state, sizes, payload CRCs, and output CRCs
remain exact. Use `--strict-addresses` when raw address identity is part of the
test.

Exit codes form a stable automation contract:

| Code | Meaning |
|---:|---|
| `0` | Captures match. |
| `1` | A valid capture differs. |
| `2` | An input is missing, corrupt, truncated, or otherwise invalid. |

## Replay PGRAPH state

PGRAPH replay resolves subchannel object bindings from the captured RAMIN image,
filters non-Kelvin methods, and applies the Kelvin state stream without starting
the emulator. It emits deterministic checkpoints for clears, `DRAW_ARRAYS`,
indexed batches, inline batches, immediate-mode batches, and presents.

Each checkpoint records its source record/method index, frame, primitive and
vertex/word count, surface bindings, important pipeline fields, and a canonical
state CRC. The CRC covers method registers, reset defaults, object bindings,
transform program and constants, viewport and composite transforms, index and
inline data, and complete immediate-vertex history. Comparing two replays
reports the first checkpoint whose command or pixel-relevant state differs.
When both sides have that checkpoint, the comparison replays up to it again
to capture the state before any end-of-batch reset. The JSON field
`first_divergence.state_diff` contains the total changed word count and up
to 64 changes. Register labels give byte offsets in the Kelvin method space.
Other arrays use zero-based word indices. A missing word is null. A final
state mismatch after matching checkpoints uses the same format. When one
stream ends early, there is no corresponding state to compare.

The PGRAPH command uses the same automation exit codes as capture comparison:
`0` for a valid replay or match, `1` for a valid replay difference, and `2` for
an invalid capture.

## Replay deterministic pixels

Pixel replay reconstructs sparse surfaces from ordered captured-memory
observations and resolves color, zeta, and vertex DMA objects through RAMIN. It
executes masked clears, fixed-function and programmable `DRAW_ARRAYS` and
indexed draws, and programmable immediate batches with float2 or float4 inputs.
It assembles triangles, strips, fans, quads, quad strips and polygons. It
supports Gouraud interpolation, Z16/Z24 depth tests and writes, and multisample
resolve. Additive blending with `SRC_ALPHA` and `ONE_MINUS_SRC_ALPHA` preserves
unknown destination channels whenever they contribute to the result.

The vertex interpreter accepts a subset of NV2A programs, including dot
products, multiply-add, maximum and reciprocal square root. It decodes signed
11/11/10-bit CMP normals, mirrors viewport writes into transform constants
58 and 59, and routes the scalar result of a paired instruction to R1.

The texture path supports stage 0 in 2D-projective mode. It
replays the rasterizer's uncompressed 8-, 16-, and 32-bit formats, including
swizzled P8 surfaces and their captured palettes, plus level zero of DXT1
and DXT3 textures. It supports point and bilinear magnification, wrap, mirror
and clamp addressing, and selected texture, diffuse and factor combinations
with a passthrough final combiner. A texture backed by a replayed surface
requires known source bytes. Texture coordinates use the captured projective Q and
perspective-correct interpolation. Direct-host texture, palette, and vertex
reads are recorded under their NV2A-visible physical-mirror addresses so replay
does not depend on process-specific host pointers.

The texture product supports independent projective outputs from a vertex
program and shared coordinate arrays on fixed-function draws. Both stages
use their own texture format, addressing, filtering and alpha kill. Edge
differences and texture interpolation follow the software rasterizer's
single-precision rounding order.

The fixed-function path also recognizes a three-stage sequence in the dashboard.
After alpha kill, the software rasterizer and replay add both RGB samples
with saturation and multiply their alpha values by the constant alpha.
Older captures that used stage zero alone can differ on these draws.

Draw execution is deferred until the memory records caused by the submission
have been consumed. Indexed checkpoints retain the submitted indices, and
physical-memory mirror addresses are normalized when fetching captured vertex
bytes. Scanout-source reads are explicitly excluded from replay inputs, so the
expected framebuffer cannot make an unimplemented pixel path pass accidentally.

On frame 0, the runtime checks up to eight distinct color allocations when
the vertical clip is set. Only fully mapped, entirely zero-filled ranges up to
16 MiB produce an initial `Memory` observation. Replay can use this evidence
before the first flip when the address and complete surface size agree.
An untouched surface without initial evidence remains unknown.

Every scanout reports known-byte coverage plus actual and expected CRC32 values.
The command reports `PASS` and exits `0` only when every output byte was produced
or initialized independently, all scanout CRCs match, captured observations do
not conflict with replay-owned bytes, and the capture contains no unsupported
draw checkpoints. A valid but incomplete replay reports `PARTIAL` and exits `1`;
corrupt input exits `2`.

## Binary format

All integers are unsigned little-endian values. The 32-byte header is:

| Field | Size |
|---|---:|
| Magic `CXNVCAP\0` | 8 bytes |
| Format version | 4 bytes |
| Endian marker `0x01020304` | 4 bytes |
| Header size | 4 bytes |
| Target frame | 4 bytes |
| Declared byte limit | 8 bytes |

Each record begins with a 32-bit type and 32-bit payload size. The writer emits
version 2 and the reader accepts versions 1 and 2. Record types include
`PushRun`, `PushWord`, `Method`, `Memory`, `Scanout`, `Finish`, `Ramin` and
`PgraphState`. Variable byte payloads carry their own size and CRC32. Readers must
skip unknown record types by payload size so later versions can add evidence
without invalidating version 1 parsers.

## Current boundary

Unsupported checkpoints include other multitexture draws, non-projective texture
modes, unrecognized vertex instructions or register combiners, non-passthrough
final combiners, alpha or stencil tests during draws, partial color masks,
other blend modes, inline arrays and unsupported immediate formats.

Inspect each scanout separately. A later frame can match byte for byte while
the initial display surface still has unknown contents. A matching CRC alone
cannot establish the result when bytes are unknown or a draw was skipped.
